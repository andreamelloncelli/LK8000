/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): internal API shared by the module's files.
// LK8000's own files include Hooks.h only.

#ifndef UIEDIT_EDITMODE_H
#define UIEDIT_EDITMODE_H

#include "Targets.h"

namespace UiEdit {

// Opens the dialog of a target (Opener.cpp); returns false if there is none.
bool Open(const Target& target);

}  // namespace UiEdit

#endif  // UIEDIT_EDITMODE_H
