#pragma once
#include <string>
#include "../vendor/qrcodegen/qrcodegen.h"

inline constexpr size_t PairingQrBytes = qrcodegen_BUFFER_LEN_FOR_VERSION(6);
inline std::string pairingUrl(const std::string& url, const std::string& code) {
    return url.empty() || code.empty() ? "" : url + "/#" + code;
}
inline bool encodePairingQr(const std::string& value, uint8_t (&modules)[PairingQrBytes]) {
    uint8_t temporary[PairingQrBytes];
    return !value.empty() && qrcodegen_encodeText(value.c_str(), temporary, modules,
        qrcodegen_Ecc_MEDIUM, 1, 6, qrcodegen_Mask_AUTO, true);
}

inline std::string pairingQrSvg(const std::string& value) {
    uint8_t modules[PairingQrBytes]{};
    if (!encodePairingQr(value, modules)) return {};
    const int size = qrcodegen_getSize(modules);
    const auto dimension = std::to_string(size + 8);
    std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + dimension + " " + dimension
        + "\" shape-rendering=\"crispEdges\"><rect width=\"100%\" height=\"100%\" fill=\"white\"/><path d=\"";
    for (int row = 0; row < size; ++row) {
        for (int col = 0; col < size; ++col) {
            if (qrcodegen_getModule(modules, col, row))
                svg += "M" + std::to_string(col + 4) + " " + std::to_string(row + 4) + "h1v1h-1z";
        }
    }
    return svg + "\"/></svg>";
}
