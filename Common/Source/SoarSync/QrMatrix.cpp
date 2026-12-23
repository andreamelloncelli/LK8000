/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: QR matrix, see QrMatrix.h.

#include "QrMatrix.h"
#include <exception>
#include <string>
#include "qrcodegen.hpp"

namespace soarsync {

std::optional<QrMatrix> MakeQr(std::string_view text) {
  try {
    const std::string copy(text);
    const auto code = qrcodegen::QrCode::encodeText(copy.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    QrMatrix qr;
    qr.size = code.getSize();
    qr.dark.resize(static_cast<size_t>(qr.size) * qr.size);
    for (int y = 0; y < qr.size; ++y) {
      for (int x = 0; x < qr.size; ++x) {
        qr.dark[y * qr.size + x] = code.getModule(x, y);
      }
    }
    return qr;
  }
  catch (const std::exception&) {
    return std::nullopt;
  }
}

int ModulePixels(const QrMatrix& qr, int pixels) {
  const int modules = qr.size + 2 * kQrQuietZone;
  return (qr.size > 0 && pixels > 0) ? pixels / modules : 0;
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

TEST_CASE("SoarSync QR of the pairing link") {
  auto qr = soarsync::MakeQr("https://soar-studio.example.org/#/device?code=BCDF-GHJK");
  REQUIRE(qr);
  CHECK(qr->size == 33);  // version 4 at medium correction
  // finder patterns: dark corners, light separator next to them
  CHECK(qr->IsDark(0, 0));
  CHECK(qr->IsDark(qr->size - 1, 0));
  CHECK(qr->IsDark(0, qr->size - 1));
  CHECK_FALSE(qr->IsDark(7, 0));
  CHECK(soarsync::ModulePixels(*qr, 300) == 7);
  CHECK(soarsync::ModulePixels(*qr, 30) == 0);
  CHECK_FALSE(soarsync::MakeQr(std::string(5000, 'x')));
}

#endif  // DOCTEST_CONFIG_DISABLE
