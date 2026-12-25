/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: keeps the device's refresh token with the server it
// belongs to. Never in the profile folder: on Android in the app-private
// folder, elsewhere a file readable by the owner only. Built only where TCHAR
// is char (Android, Kobo, Linux), like the rest of the module.

#ifndef SOARSYNC_TOKENSTORE_H
#define SOARSYNC_TOKENSTORE_H

#ifndef UNICODE

#include <optional>
#include <string>
#include <string_view>

namespace soarsync {

struct StoredLink {
  std::string origin;         // https://host of the server that issued the token
  std::string refresh_token;
  std::string account_name;   // shown as "Connected to ..."
};

std::string SerialiseLink(const StoredLink& link);
std::optional<StoredLink> ParseLink(std::string_view text);

// Written to a temporary file with owner-only permissions, synced, then renamed.
bool SaveLink(const std::string& path, const StoredLink& link);
std::optional<StoredLink> LoadLink(const std::string& path);
bool ForgetLink(const std::string& path);

// The stored link, only when it belongs to this server; a link to another server is never used.
std::optional<StoredLink> LinkFor(const std::string& path, std::string_view origin);

// Where the link lives on this system; empty when there is no private folder.
// On Kobo the LK8000 folder is on the FAT partition shared over USB, where
// file permissions do not apply: whoever holds the e-reader can copy the token.
// Its scope is only adding flights, and it can be revoked from My devices.
std::string LinkPath();

// A file of the sync module in the same private folder; empty when there is none.
std::string PrivatePath(const char* name);

// Server address chosen by the pilot, kept next to the link; the default when none.
std::string LoadServer();
bool SaveServer(const std::string& address);

}  // namespace soarsync

#endif  // UNICODE

#endif  // SOARSYNC_TOKENSTORE_H
