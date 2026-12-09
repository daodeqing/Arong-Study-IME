#include "core/dbus_client.h"

#include "core/dbus_contract.h"

#include <cstdint>
#include <cstring>
#include <utility>

namespace arong_study::dbus {

BusPtr OpenUserBus() {
    sd_bus *raw = nullptr;
    if (sd_bus_open_user(&raw) < 0 || raw == nullptr) {
        return nullptr;
    }
    // Bound synchronous D-Bus RPCs so a wedged peer cannot freeze CLI or settings UI for 25s.
    sd_bus_set_method_call_timeout(raw, 1500000ULL);
    return BusPtr(raw);
}

bool QueryArongStudyStatus(sd_bus *bus, nlohmann::json *json_out) {
    if (bus == nullptr) {
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kArongPath,
                                     dbus_contract::kArongIface, "GetStatus", &err.raw, &raw_reply, "");
    MsgPtr reply(raw_reply);
    if (r < 0 || !reply) {
        return false;
    }
    const char *payload = nullptr;
    if (sd_bus_message_read(reply.get(), "s", &payload) < 0 || payload == nullptr) {
        return false;
    }
    auto parsed = nlohmann::json::parse(payload, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return false;
    }
    if (json_out != nullptr) {
        *json_out = std::move(parsed);
    }
    return true;
}

bool CallArongStudyVoid(sd_bus *bus, const char *method, std::string *error_out) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kArongPath,
                                     dbus_contract::kArongIface, method, &err.raw, &raw_reply, "");
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool CallArongStudyString(sd_bus *bus, const char *method, const std::string &arg, std::string *error_out) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kArongPath,
                                     dbus_contract::kArongIface, method, &err.raw, &raw_reply, "s", arg.c_str());
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool CallControllerVoid(sd_bus *bus, const char *method, std::string *error_out) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                                     dbus_contract::kControllerIface, method, &err.raw, &raw_reply, "");
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool CallControllerString(sd_bus *bus, const char *method, const std::string &arg, std::string *error_out) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                                     dbus_contract::kControllerIface, method, &err.raw, &raw_reply, "s", arg.c_str());
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool QueryControllerStateAndIm(sd_bus *bus, int *state_out, std::string *im_out) {
    if (bus == nullptr) {
        return false;
    }
    BusError err1;
    sd_bus_message *raw_state = nullptr;
    if (sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                           dbus_contract::kControllerIface, "State", &err1.raw, &raw_state, "") < 0 ||
        raw_state == nullptr) {
        return false;
    }
    MsgPtr state_reply(raw_state);
    int32_t state_val = 0;
    if (sd_bus_message_read(state_reply.get(), "i", &state_val) < 0) {
        return false;
    }

    BusError err2;
    sd_bus_message *raw_im = nullptr;
    std::string im_val;
    if (sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                           dbus_contract::kControllerIface, "CurrentInputMethod", &err2.raw, &raw_im, "") >= 0 &&
        raw_im != nullptr) {
        MsgPtr im_reply(raw_im);
        const char *im_cstr = nullptr;
        if (sd_bus_message_read(im_reply.get(), "s", &im_cstr) >= 0 && im_cstr != nullptr) {
            im_val = im_cstr;
        }
    }

    if (state_out != nullptr) {
        *state_out = static_cast<int>(state_val);
    }
    if (im_out != nullptr) {
        *im_out = std::move(im_val);
    }
    return true;
}

bool QueryControllerGroupInfo(sd_bus *bus, std::string *group_out, std::string *default_layout_out,
                              std::vector<ImEntry> *items_out) {
    if (bus == nullptr) {
        return false;
    }
    BusError err1;
    sd_bus_message *raw_group = nullptr;
    if (sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                           dbus_contract::kControllerIface, "CurrentInputMethodGroup", &err1.raw, &raw_group, "") < 0 ||
        raw_group == nullptr) {
        return false;
    }
    MsgPtr group_reply(raw_group);
    const char *group_cstr = nullptr;
    if (sd_bus_message_read(group_reply.get(), "s", &group_cstr) < 0 || group_cstr == nullptr) {
        return false;
    }
    const std::string group_name(group_cstr);

    BusError err2;
    sd_bus_message *raw_info = nullptr;
    if (sd_bus_call_method(bus, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                           dbus_contract::kControllerIface, "InputMethodGroupInfo", &err2.raw, &raw_info, "s",
                           group_name.c_str()) < 0 ||
        raw_info == nullptr) {
        return false;
    }
    MsgPtr info_reply(raw_info);

    const char *layout_cstr = nullptr;
    if (sd_bus_message_read(info_reply.get(), "s", &layout_cstr) < 0 || layout_cstr == nullptr) {
        return false;
    }
    std::string layout(layout_cstr);

    if (sd_bus_message_enter_container(info_reply.get(), 'a', "(ss)") < 0) {
        return false;
    }
    std::vector<ImEntry> items;
    for (;;) {
        const char *im_name = nullptr;
        const char *im_layout = nullptr;
        const int r = sd_bus_message_read(info_reply.get(), "(ss)", &im_name, &im_layout);
        if (r < 0) {
            return false;
        }
        if (r == 0) {
            break;
        }
        items.push_back(ImEntry{im_name != nullptr ? im_name : "", im_layout != nullptr ? im_layout : ""});
    }
    if (sd_bus_message_exit_container(info_reply.get()) < 0) {
        return false;
    }

    if (group_out != nullptr) {
        *group_out = group_name;
    }
    if (default_layout_out != nullptr) {
        *default_layout_out = std::move(layout);
    }
    if (items_out != nullptr) {
        *items_out = std::move(items);
    }
    return true;
}

bool SetControllerGroupInfo(sd_bus *bus, const std::string &group, const std::string &default_layout,
                            const std::vector<ImEntry> &items, std::string *error_out) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    sd_bus_message *raw_call = nullptr;
    if (sd_bus_message_new_method_call(bus, &raw_call, dbus_contract::kFcitxService, dbus_contract::kControllerPath,
                                       dbus_contract::kControllerIface, "SetInputMethodGroupInfo") < 0 ||
        raw_call == nullptr) {
        if (error_out != nullptr) {
            *error_out = "Failed to allocate SetInputMethodGroupInfo message";
        }
        return false;
    }
    MsgPtr call(raw_call);

    if (sd_bus_message_append(call.get(), "ss", group.c_str(), default_layout.c_str()) < 0 ||
        sd_bus_message_open_container(call.get(), 'a', "(ss)") < 0) {
        if (error_out != nullptr) {
            *error_out = "Failed to encode group header";
        }
        return false;
    }
    for (const ImEntry &item : items) {
        if (sd_bus_message_append(call.get(), "(ss)", item.name.c_str(), item.layout.c_str()) < 0) {
            if (error_out != nullptr) {
                *error_out = "Failed to encode input method entry";
            }
            return false;
        }
    }
    if (sd_bus_message_close_container(call.get()) < 0) {
        if (error_out != nullptr) {
            *error_out = "Failed to close group entry array";
        }
        return false;
    }

    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call(bus, call.get(), 0, &err.raw, &raw_reply);
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

} // namespace arong_study::dbus
