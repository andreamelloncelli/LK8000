/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: QR code of the pairing link as a grid of dark and light
// modules, ready to be drawn. Uses Project Nayuki's QR Code generator (MIT).

#ifndef SOARSYNC_QRMATRIX_H
#define SOARSYNC_QRMATRIX_H

#include <optional>
#include <string_view>
#include <vector>

namespace soarsync {

// Light modules a reader needs around the code.
constexpr int kQrQuietZone = 4;

struct QrMatrix {
  int size = 0;             // modules per side, without the quiet zone
  std::vector<bool> dark;   // size * size, row by row

  bool IsDark(int x, int y) const { return dark[y * size + x]; }
};

// Medium error correction; nothing when the text does not fit or encoding fails.
std::optional<QrMatrix> MakeQr(std::string_view text);

// Whole pixels per module so that code and quiet zone fit in `pixels`; 0 if they don't.
int ModulePixels(const QrMatrix& qr, int pixels);

}  // namespace soarsync

#endif  // SOARSYNC_QRMATRIX_H
