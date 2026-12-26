/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   Polar.h
 * Author: Bruno de Lacheisserie
 */
#pragma once
#include "WinPilot.h"
#include "Quadratic.h"
#include <string_view>
#include "utils/zzip_file_stream.h"

void WeightOffset(double wload);

bool ReadWinPilotPolar();

// The polar a profile names, opened as the polar loader opens it (absolute, _Polars, old name, system);
// szFile (MAX_PATH characters) receives the path tried last. Also used by Soar Studio sync.
zzip_file_stream OpenPolarFile(const TCHAR* polar_name, TCHAR* szFile);


namespace GliderPolar {

bool Update(const Quadratic& polar, double DryWeight, double BallastWeight);

bool Update(const Quadratic& polar);

bool Update(double sproj, double ar, double auw,
            const std::string_view& harness);

} // namespace GliderPolar
