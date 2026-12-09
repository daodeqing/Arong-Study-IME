#pragma once

#include <nlohmann/json.hpp>
#include <systemd/sd-bus.h>

#include <memory>
#include <string>
#include <vector>

namespace arong_study::dbus {

struct BusDeleter {
    void operator()(sd_bus *bus) const noexcept {
        if (bus != nullptr) {
            sd_bus_flush_close_unref(bus);
        }
    }
};
using BusPtr = std::unique_ptr<sd_bus, BusDeleter>;

struct MsgDeleter {
    void operator()(sd_bus_message *msg) const noexcept {
        if (msg != nullptr) {
            sd_bus_message_unref(msg);
        }
    }
};
using MsgPtr = std::unique_ptr<sd_bus_message, MsgDeleter>;

struct SlotDeleter {
    void operator()(sd_bus_slot *slot) const noexcept {
        if (slot != nullptr) {
            sd_bus_slot_unref(slot);
        }
    }
};
using SlotPtr = std::unique_ptr<sd_bus_slot, SlotDeleter>;

struct BusError {
    sd_bus_error raw = SD_BUS_ERROR_NULL;

    BusError() = default;
    ~BusError() {
        sd_bus_error_free(&raw);
    }
    BusError(const BusError &) = delete;
    BusError &operator=(const BusError &) = delete;

    std::string Message() const {
        if (raw.message != nullptr && raw.message[0] != '\0') {
            return raw.message;
        }
        if (raw.name != nullptr && raw.name[0] != '\0') {
            return raw.name;
        }
        return {};
    }
};

struct ImEntry {
    std::string name;
    std::string layout;
};

BusPtr OpenUserBus();

bool QueryArongStudyStatus(sd_bus *bus, nlohmann::json *json_out);
bool CallArongStudyVoid(sd_bus *bus, const char *method, std::string *error_out = nullptr);
bool CallArongStudyString(sd_bus *bus, const char *method, const std::string &arg, std::string *error_out = nullptr);

bool CallControllerVoid(sd_bus *bus, const char *method, std::string *error_out = nullptr);
bool CallControllerString(sd_bus *bus, const char *method, const std::string &arg, std::string *error_out = nullptr);

bool QueryControllerStateAndIm(sd_bus *bus, int *state_out, std::string *im_out);
bool QueryControllerGroupInfo(sd_bus *bus, std::string *group_out, std::string *default_layout_out,
                              std::vector<ImEntry> *items_out);
bool SetControllerGroupInfo(sd_bus *bus, const std::string &group, const std::string &default_layout,
                            const std::vector<ImEntry> &items, std::string *error_out = nullptr);

} // namespace arong_study::dbus
