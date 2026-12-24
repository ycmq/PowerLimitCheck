#pragma once

#include "win_common.h"

#include <wbemidl.h>
#include <oleauto.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace plc::win {

enum class WmiStatus {
    Ok,
    NotFound,
    AccessDenied,
    Error
};

template <typename T>
struct WmiResult {
    WmiStatus status = WmiStatus::Error;
    HRESULT hr = E_FAIL;
    T value{};

    bool ok() const { return status == WmiStatus::Ok; }
    bool denied() const { return status == WmiStatus::AccessDenied; }
};

class ComInitializer {
public:
    ComInitializer();
    ~ComInitializer();

    ComInitializer(const ComInitializer&) = delete;
    ComInitializer& operator=(const ComInitializer&) = delete;

    bool ok() const { return ok_; }

private:
    bool needs_uninit_ = false;
    bool ok_ = false;
};

struct WmiObjectDeleter {
    void operator()(IWbemClassObject* p) const {
        if (p) p->Release();
    }
};

class WmiConnection {
public:
    WmiConnection() = default;
    ~WmiConnection();

    WmiConnection(const WmiConnection&) = delete;
    WmiConnection& operator=(const WmiConnection&) = delete;

    WmiStatus Connect(const wchar_t* namespace_path);
    bool IsConnected() const { return services_ != nullptr; }

    WmiResult<std::vector<IWbemClassObject*>> QueryObjects(const wchar_t* wql);
    static void ReleaseObjects(std::vector<IWbemClassObject*>& objs);

    static std::optional<std::string> GetStringProp(IWbemClassObject* obj, const wchar_t* name);
    static std::optional<int64_t> GetIntProp(IWbemClassObject* obj, const wchar_t* name);

    WmiResult<int64_t> ExecInstanceMethodNoArgs(
        const wchar_t* class_name,
        const wchar_t* method_name,
        const wchar_t* out_param_name);

    WmiResult<int64_t> ExecInstanceMethodUint32In(
        const wchar_t* class_name,
        const wchar_t* method_name,
        const wchar_t* in_param_name,
        uint32_t in_value,
        const wchar_t* out_param_name);

    WmiStatus ExecInstanceMethodUint32InNoOut(
        const wchar_t* class_name,
        const wchar_t* method_name,
        const wchar_t* in_param_name,
        uint32_t in_value);

    WmiResult<int64_t> ExecInstanceMethodTwoUint32In(
        const wchar_t* class_name,
        const wchar_t* method_name,
        const wchar_t* in_param1_name,
        uint32_t in_value1,
        const wchar_t* in_param2_name,
        uint32_t in_value2,
        const wchar_t* out_param_name);

private:
    static WmiStatus HrToStatus(HRESULT hr);
    IWbemServices* services_ = nullptr;
};

} // namespace plc::win
