#pragma once

#include "pch.h"

// 视频呈现后端枚举与 ini 串映射（N188）
enum class Backend { Wid, OpenGL };
enum class BackendChoice { Auto, Wid, OpenGL };

inline const char *backendName(Backend backend) {
    return backend == Backend::OpenGL ? "opengl" : "wid";
}

inline const char *backendChoiceName(BackendChoice choice) {
    switch (choice) {
    case BackendChoice::OpenGL:
        return "opengl";
    case BackendChoice::Wid:
        return "wid";
    case BackendChoice::Auto:
        break;
    }
    return "auto";
}

inline std::optional<BackendChoice> backendChoiceFromName(const QString &value) {
    if (value == QLatin1String(backendChoiceName(BackendChoice::Auto)))
        return BackendChoice::Auto;
    if (value == QLatin1String(backendChoiceName(BackendChoice::Wid)))
        return BackendChoice::Wid;
    if (value == QLatin1String(backendChoiceName(BackendChoice::OpenGL)))
        return BackendChoice::OpenGL;
    return std::nullopt;
}
