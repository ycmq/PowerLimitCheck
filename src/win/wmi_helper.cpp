#include "wmi_helper.h"

#include <atomic>

namespace plc::win {

namespace {
std::atomic<bool> g_com_security_attempted{false};
}

ComInitializer::ComInitializer() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hr == S_OK || hr == S_FALSE) {
        needs_uninit_ = true;
        ok_ = true;
    } else if (hr == RPC_E_CHANGED_MODE) {
        // Already initialized as STA on this thread — COM calls still work.
        ok_ = true;
    } else {
        ok_ = false;
        return;
    }

    bool expected = false;
    if (g_com_security_attempted.compare_exchange_strong(expected, true)) {
        HRESULT sec_hr = CoInitializeSecurity(
            nullptr,
            -1,
            nullptr,
            nullptr,
            RPC_C_AUTHN_LEVEL_DEFAULT,
            RPC_C_IMP_LEVEL_IMPERSONATE,
            nullptr,
            EOAC_NONE,
            nullptr);
        (void)sec_hr; // RPC_E_TOO_LATE is expected and benign if already set.
    }
}

ComInitializer::~ComInitializer() {
    if (needs_uninit_) {
        CoUninitialize();
    }
}

WmiConnection::~WmiConnection() {
    if (services_) {
        services_->Release();
        services_ = nullptr;
    }
}

WmiStatus WmiConnection::HrToStatus(HRESULT hr) {
    if (SUCCEEDED(hr)) return WmiStatus::Ok;
    if (hr == E_ACCESSDENIED || hr == static_cast<HRESULT>(WBEM_E_ACCESS_DENIED)) {
        return WmiStatus::AccessDenied;
    }
    if (hr == static_cast<HRESULT>(WBEM_E_NOT_FOUND) ||
        hr == static_cast<HRESULT>(WBEM_E_INVALID_CLASS) ||
        hr == static_cast<HRESULT>(WBEM_E_INVALID_NAMESPACE)) {
        return WmiStatus::NotFound;
    }
    return WmiStatus::Error;
}

WmiStatus WmiConnection::Connect(const wchar_t* namespace_path) {
    if (services_) {
        services_->Release();
        services_ = nullptr;
    }

    IWbemLocator* locator = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_WbemLocator,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IWbemLocator,
        reinterpret_cast<void**>(&locator));
    if (FAILED(hr) || !locator) {
        return HrToStatus(hr);
    }

    BSTR ns = SysAllocString(namespace_path);
    if (!ns) {
        locator->Release();
        return WmiStatus::Error;
    }

    hr = locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services_);
    SysFreeString(ns);
    locator->Release();

    if (FAILED(hr) || !services_) {
        services_ = nullptr;
        return HrToStatus(hr);
    }

    hr = CoSetProxyBlanket(
        services_,
        RPC_C_AUTHN_WINNT,
        RPC_C_AUTHZ_NONE,
        nullptr,
        RPC_C_AUTHN_LEVEL_CALL,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE);
    if (FAILED(hr)) {
        services_->Release();
        services_ = nullptr;
        return HrToStatus(hr);
    }
    return WmiStatus::Ok;
}

WmiResult<std::vector<IWbemClassObject*>> WmiConnection::QueryObjects(const wchar_t* wql) {
    WmiResult<std::vector<IWbemClassObject*>> res;
    if (!services_) {
        res.status = WmiStatus::Error;
        return res;
    }

    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(wql);
    if (!lang || !query) {
        if (lang) SysFreeString(lang);
        if (query) SysFreeString(query);
        return res;
    }

    IEnumWbemClassObject* enumerator = nullptr;
    HRESULT hr = services_->ExecQuery(
        lang,
        query,
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
        nullptr,
        &enumerator);
    SysFreeString(lang);
    SysFreeString(query);

    res.hr = hr;
    if (FAILED(hr) || !enumerator) {
        res.status = HrToStatus(hr);
        return res;
    }

    while (true) {
        IWbemClassObject* obj = nullptr;
        ULONG returned = 0;
        HRESULT nhr = enumerator->Next(3000, 1, &obj, &returned);
        if (FAILED(nhr)) {
            res.hr = nhr;
            res.status = HrToStatus(nhr);
            break;
        }
        if (returned == 0 || !obj) {
            break;
        }
        res.value.push_back(obj);
    }
    enumerator->Release();

    if (res.status != WmiStatus::AccessDenied && res.status != WmiStatus::NotFound) {
        res.status = res.value.empty() ? WmiStatus::NotFound : WmiStatus::Ok;
    }
    if (res.status != WmiStatus::Ok && !res.value.empty()) {
        ReleaseObjects(res.value);
    }
    return res;
}

void WmiConnection::ReleaseObjects(std::vector<IWbemClassObject*>& objs) {
    for (auto* p : objs) {
        if (p) p->Release();
    }
    objs.clear();
}

std::optional<std::string> WmiConnection::GetStringProp(IWbemClassObject* obj, const wchar_t* name) {
    if (!obj) return std::nullopt;
    VARIANT vt;
    VariantInit(&vt);
    HRESULT hr = obj->Get(name, 0, &vt, nullptr, nullptr);
    if (FAILED(hr)) return std::nullopt;

    std::optional<std::string> out;
    if (vt.vt == VT_BSTR && vt.bstrVal) {
        out = WidePtrToUtf8(vt.bstrVal);
    }
    VariantClear(&vt);
    return out;
}

std::optional<int64_t> WmiConnection::GetIntProp(IWbemClassObject* obj, const wchar_t* name) {
    if (!obj) return std::nullopt;
    VARIANT vt;
    VariantInit(&vt);
    HRESULT hr = obj->Get(name, 0, &vt, nullptr, nullptr);
    if (FAILED(hr)) return std::nullopt;

    std::optional<int64_t> out;
    switch (vt.vt) {
        case VT_I1:   out = vt.cVal; break;
        case VT_UI1:  out = vt.bVal; break;
        case VT_I2:   out = vt.iVal; break;
        case VT_UI2:  out = vt.uiVal; break;
        case VT_I4:   out = vt.lVal; break;
        case VT_UI4:  out = vt.ulVal; break;
        case VT_INT:  out = vt.intVal; break;
        case VT_UINT: out = vt.uintVal; break;
        case VT_I8:   out = vt.llVal; break;
        case VT_UI8:  out = static_cast<int64_t>(vt.ullVal); break;
        case VT_BOOL: out = (vt.boolVal != VARIANT_FALSE) ? 1 : 0; break;
        default: break;
    }
    VariantClear(&vt);
    return out;
}

WmiResult<int64_t> WmiConnection::ExecInstanceMethodNoArgs(
    const wchar_t* class_name,
    const wchar_t* method_name,
    const wchar_t* out_param_name) {
    WmiResult<int64_t> res;
    if (!services_) {
        res.status = WmiStatus::Error;
        return res;
    }

    std::wstring wql = L"SELECT * FROM ";
    wql += class_name;
    auto objs = QueryObjects(wql.c_str());
    res.hr = objs.hr;
    if (!objs.ok() || objs.value.empty()) {
        res.status = objs.status;
        return res;
    }

    IWbemClassObject* inst = objs.value[0];
    VARIANT relpath;
    VariantInit(&relpath);
    HRESULT hr = inst->Get(L"__RELPATH", 0, &relpath, nullptr, nullptr);
    if (FAILED(hr) || relpath.vt != VT_BSTR || !relpath.bstrVal) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    BSTR method_bstr = SysAllocString(method_name);
    IWbemClassObject* out_obj = nullptr;
    hr = services_->ExecMethod(relpath.bstrVal, method_bstr, 0, nullptr, nullptr, &out_obj, nullptr);
    SysFreeString(method_bstr);
    VariantClear(&relpath);
    ReleaseObjects(objs.value);

    res.hr = hr;
    if (FAILED(hr) || !out_obj) {
        if (out_obj) out_obj->Release();
        res.status = HrToStatus(hr);
        return res;
    }

    auto val = GetIntProp(out_obj, out_param_name);
    out_obj->Release();
    if (!val.has_value()) {
        res.status = WmiStatus::NotFound;
        return res;
    }
    res.status = WmiStatus::Ok;
    res.value = *val;
    return res;
}

WmiResult<int64_t> WmiConnection::ExecInstanceMethodUint32In(
    const wchar_t* class_name,
    const wchar_t* method_name,
    const wchar_t* in_param_name,
    uint32_t in_value,
    const wchar_t* out_param_name) {
    WmiResult<int64_t> res;
    if (!services_) {
        res.status = WmiStatus::Error;
        return res;
    }

    std::wstring wql = L"SELECT * FROM ";
    wql += class_name;
    auto objs = QueryObjects(wql.c_str());
    res.hr = objs.hr;
    if (!objs.ok() || objs.value.empty()) {
        res.status = objs.status;
        return res;
    }

    IWbemClassObject* inst = objs.value[0];
    VARIANT relpath;
    VariantInit(&relpath);
    HRESULT hr = inst->Get(L"__RELPATH", 0, &relpath, nullptr, nullptr);
    if (FAILED(hr) || relpath.vt != VT_BSTR || !relpath.bstrVal) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    BSTR class_bstr = SysAllocString(class_name);
    IWbemClassObject* cls_obj = nullptr;
    hr = services_->GetObject(class_bstr, 0, nullptr, &cls_obj, nullptr);
    SysFreeString(class_bstr);
    if (FAILED(hr) || !cls_obj) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    BSTR method_bstr = SysAllocString(method_name);
    IWbemClassObject* in_sig = nullptr;
    hr = cls_obj->GetMethod(method_bstr, 0, &in_sig, nullptr);
    cls_obj->Release();
    if (FAILED(hr) || !in_sig) {
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    IWbemClassObject* in_inst = nullptr;
    hr = in_sig->SpawnInstance(0, &in_inst);
    in_sig->Release();
    if (FAILED(hr) || !in_inst) {
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    // Use VT_I4 for uint32 WMI [in] parameters (per Windows WMI COM marshalling requirement).
    VARIANT in_var;
    VariantInit(&in_var);
    in_var.vt = VT_I4;
    in_var.lVal = static_cast<LONG>(in_value);
    hr = in_inst->Put(in_param_name, 0, &in_var, 0);
    VariantClear(&in_var);

    if (FAILED(hr)) {
        in_inst->Release();
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    IWbemClassObject* out_obj = nullptr;
    hr = services_->ExecMethod(relpath.bstrVal, method_bstr, 0, nullptr, in_inst, &out_obj, nullptr);
    in_inst->Release();
    SysFreeString(method_bstr);
    VariantClear(&relpath);
    ReleaseObjects(objs.value);

    res.hr = hr;
    if (FAILED(hr) || !out_obj) {
        if (out_obj) out_obj->Release();
        res.status = HrToStatus(hr);
        return res;
    }

    auto val = GetIntProp(out_obj, out_param_name);
    out_obj->Release();
    if (!val.has_value()) {
        res.status = WmiStatus::NotFound;
        return res;
    }
    res.status = WmiStatus::Ok;
    res.value = *val;
    return res;
}

WmiStatus WmiConnection::ExecInstanceMethodUint32InNoOut(
    const wchar_t* class_name,
    const wchar_t* method_name,
    const wchar_t* in_param_name,
    uint32_t in_value) {
    if (!services_) return WmiStatus::Error;

    std::wstring wql = L"SELECT * FROM ";
    wql += class_name;
    auto objs = QueryObjects(wql.c_str());
    if (!objs.ok() || objs.value.empty()) {
        return objs.status;
    }

    IWbemClassObject* inst = objs.value[0];
    VARIANT relpath;
    VariantInit(&relpath);
    HRESULT hr = inst->Get(L"__RELPATH", 0, &relpath, nullptr, nullptr);
    if (FAILED(hr) || relpath.vt != VT_BSTR || !relpath.bstrVal) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        return HrToStatus(hr);
    }

    BSTR class_bstr = SysAllocString(class_name);
    IWbemClassObject* cls_obj = nullptr;
    hr = services_->GetObject(class_bstr, 0, nullptr, &cls_obj, nullptr);
    SysFreeString(class_bstr);
    if (FAILED(hr) || !cls_obj) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        return HrToStatus(hr);
    }

    BSTR method_bstr = SysAllocString(method_name);
    IWbemClassObject* in_sig = nullptr;
    hr = cls_obj->GetMethod(method_bstr, 0, &in_sig, nullptr);
    cls_obj->Release();
    if (FAILED(hr) || !in_sig) {
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        return HrToStatus(hr);
    }

    IWbemClassObject* in_inst = nullptr;
    hr = in_sig->SpawnInstance(0, &in_inst);
    in_sig->Release();
    if (FAILED(hr) || !in_inst) {
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        return HrToStatus(hr);
    }

    VARIANT in_var;
    VariantInit(&in_var);
    in_var.vt = VT_I4;
    in_var.lVal = static_cast<LONG>(in_value);
    hr = in_inst->Put(in_param_name, 0, &in_var, 0);
    VariantClear(&in_var);

    if (FAILED(hr)) {
        in_inst->Release();
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        return HrToStatus(hr);
    }

    IWbemClassObject* out_obj = nullptr;
    hr = services_->ExecMethod(relpath.bstrVal, method_bstr, 0, nullptr, in_inst, &out_obj, nullptr);
    if (out_obj) out_obj->Release();
    in_inst->Release();
    SysFreeString(method_bstr);
    VariantClear(&relpath);
    ReleaseObjects(objs.value);
    return HrToStatus(hr);
}

WmiResult<int64_t> WmiConnection::ExecInstanceMethodTwoUint32In(
    const wchar_t* class_name,
    const wchar_t* method_name,
    const wchar_t* in_param1_name,
    uint32_t in_value1,
    const wchar_t* in_param2_name,
    uint32_t in_value2,
    const wchar_t* out_param_name) {
    WmiResult<int64_t> res;
    if (!services_) {
        res.status = WmiStatus::Error;
        return res;
    }

    std::wstring wql = L"SELECT * FROM ";
    wql += class_name;
    auto objs = QueryObjects(wql.c_str());
    res.hr = objs.hr;
    if (!objs.ok() || objs.value.empty()) {
        res.status = objs.status;
        return res;
    }

    IWbemClassObject* inst = objs.value[0];
    VARIANT relpath;
    VariantInit(&relpath);
    HRESULT hr = inst->Get(L"__RELPATH", 0, &relpath, nullptr, nullptr);
    if (FAILED(hr) || relpath.vt != VT_BSTR || !relpath.bstrVal) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    BSTR class_bstr = SysAllocString(class_name);
    IWbemClassObject* cls_obj = nullptr;
    hr = services_->GetObject(class_bstr, 0, nullptr, &cls_obj, nullptr);
    SysFreeString(class_bstr);
    if (FAILED(hr) || !cls_obj) {
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    BSTR method_bstr = SysAllocString(method_name);
    IWbemClassObject* in_sig = nullptr;
    hr = cls_obj->GetMethod(method_bstr, 0, &in_sig, nullptr);
    cls_obj->Release();
    if (FAILED(hr) || !in_sig) {
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    IWbemClassObject* in_inst = nullptr;
    hr = in_sig->SpawnInstance(0, &in_inst);
    in_sig->Release();
    if (FAILED(hr) || !in_inst) {
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    VARIANT v1;
    VariantInit(&v1);
    v1.vt = VT_I4;
    v1.lVal = static_cast<LONG>(in_value1);
    hr = in_inst->Put(in_param1_name, 0, &v1, 0);
    VariantClear(&v1);

    if (SUCCEEDED(hr)) {
        VARIANT v2;
        VariantInit(&v2);
        v2.vt = VT_I4;
        v2.lVal = static_cast<LONG>(in_value2);
        hr = in_inst->Put(in_param2_name, 0, &v2, 0);
        VariantClear(&v2);
    }

    if (FAILED(hr)) {
        in_inst->Release();
        SysFreeString(method_bstr);
        VariantClear(&relpath);
        ReleaseObjects(objs.value);
        res.hr = hr;
        res.status = HrToStatus(hr);
        return res;
    }

    IWbemClassObject* out_obj = nullptr;
    hr = services_->ExecMethod(relpath.bstrVal, method_bstr, 0, nullptr, in_inst, &out_obj, nullptr);
    in_inst->Release();
    SysFreeString(method_bstr);
    VariantClear(&relpath);
    ReleaseObjects(objs.value);

    res.hr = hr;
    if (FAILED(hr) || !out_obj) {
        if (out_obj) out_obj->Release();
        res.status = HrToStatus(hr);
        return res;
    }

    auto val = GetIntProp(out_obj, out_param_name);
    out_obj->Release();
    if (!val.has_value()) {
        res.status = WmiStatus::NotFound;
        return res;
    }
    res.status = WmiStatus::Ok;
    res.value = *val;
    return res;
}

} // namespace plc::win
