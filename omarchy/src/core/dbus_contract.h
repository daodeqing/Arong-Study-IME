#pragma once

namespace arong_study::dbus_contract {

inline constexpr const char *kFcitxService = "org.fcitx.Fcitx5";
inline constexpr const char *kControllerPath = "/controller";
inline constexpr const char *kControllerIface = "org.fcitx.Fcitx.Controller1";
inline constexpr const char *kArongPath = "/org/fcitx/Fcitx5/ArongStudy";
inline constexpr const char *kArongIface = "org.fcitx.Fcitx5.ArongStudy1";
inline constexpr const char *kInputMethodName = "arongstudy";
inline constexpr const char *kPluginId = "community.arong-study-ime";

} // namespace arong_study::dbus_contract
