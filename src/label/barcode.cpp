// SPDX-License-Identifier: Apache-2.0
#include "label/barcode.h"

#include <ZXing/BitMatrix.h>
#include <ZXing/CharacterSet.h>
#include <ZXing/MultiFormatWriter.h>

#include <exception>

namespace lvd::label {

core::Result<Symbol> encode(core::BarcodeKind kind, const std::string& data) {
    if (kind == core::BarcodeKind::None) return core::fail(core::ErrorCode::InvalidFormat, "no barcode type");
    if (data.empty()) return core::fail(core::ErrorCode::InvalidFormat, "the barcode has no data");
    if (data.size() > 512) return core::fail(core::ErrorCode::InvalidFormat, "barcode data longer than 512 bytes");
    ZXing::BarcodeFormat format = ZXing::BarcodeFormat::QRCode;
    switch (kind) {
        case core::BarcodeKind::Code128:
            for (unsigned char c : data)
                if (c < 0x20 || c > 0x7e)
                    return core::fail(core::ErrorCode::InvalidFormat, "Code 128 takes printable ASCII only: \"" + data + "\"");
            format = ZXing::BarcodeFormat::Code128;
            break;
        case core::BarcodeKind::QrCode: format = ZXing::BarcodeFormat::QRCode; break;
        case core::BarcodeKind::DataMatrix: format = ZXing::BarcodeFormat::DataMatrix; break;
        case core::BarcodeKind::None: break;
    }
    // zxing reports bad input with exceptions: they stop here (no exception crosses a module boundary).
    try {
        ZXing::MultiFormatWriter writer(format);
        writer.setMargin(0);
        if (kind != core::BarcodeKind::Code128) writer.setEncoding(ZXing::CharacterSet::UTF8);
        const ZXing::BitMatrix m = writer.encode(data, 0, 0);
        if (m.width() <= 0 || m.height() <= 0) return core::fail(core::ErrorCode::InvalidFormat, "the barcode could not be encoded");
        Symbol s;
        s.width = m.width();
        s.height = kind == core::BarcodeKind::Code128 ? 1 : m.height();  // a linear symbol: every row is the same
        s.modules.resize(static_cast<std::size_t>(s.width) * static_cast<std::size_t>(s.height));
        for (int y = 0; y < s.height; ++y)
            for (int x = 0; x < s.width; ++x)
                s.modules[static_cast<std::size_t>(y) * static_cast<std::size_t>(s.width) + static_cast<std::size_t>(x)] = m.get(x, y) ? 1 : 0;
        return s;
    } catch (const std::exception& e) {
        return core::fail(core::ErrorCode::InvalidFormat, std::string("barcode: ") + e.what());
    } catch (...) {
        return core::fail(core::ErrorCode::InvalidFormat, "barcode: encoding failed");
    }
}

}  // namespace lvd::label
