/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, shared by every kind of file: the strict transport (one kept-alive connection, streamed
// uploads), and what may leave the device or reach the log: token shape, file name, error code.

#ifndef SOARSYNC_SYNCTRANSPORT_H
#define SOARSYNC_SYNCTRANSPORT_H

#ifndef UNICODE

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace soarsync {

struct HttpAnswer {
  long status = 0;          // 0: no answer (network, TLS, stopped)
  std::string body;
  long retry_after = 0;     // seconds, 0 when absent
  std::string failure;      // the transport's reason when status is 0
  std::string trace;        // allowlisted connection lines, for the session log
};

using HttpCall = std::function<HttpAnswer(const std::string& url, const std::vector<std::string>& headers,
                                          const std::string& body, const std::string& content_type, long timeout_s)>;

// A request body made piece by piece: fills the buffer, returns the bytes written, 0 at the end, -1 to stop.
using BodyReader = std::function<long(char* buffer, size_t size)>;
using UploadCall = std::function<HttpAnswer(const std::string& url, const std::vector<std::string>& headers,
                                            const BodyReader& body, const std::string& content_type, long timeout_s)>;

// The strict transport, one kept-alive connection for all the calls of a run: small requests and streamed
// uploads. The flag, when given, stops a transfer at once.
struct StrictCalls {
  HttpCall http;
  UploadCall upload;
};
StrictCalls StrictTransport(const std::atomic<bool>* abort = nullptr);

// The shape Soar Studio issues: the prefix and 43 base64url characters. Anything else is not
// stored, not sent in a header, and cannot slip past the log scrubber.
bool LooksLikeToken(const std::string& token, std::string_view prefix);

// The file name sent as X-Soar-Filename: ASCII letters, digits, dot, dash, underscore and space only,
// at most 100 characters; empty (not sent) otherwise.
std::string DisplayName(std::string_view name);

// The `error` code of a JSON answer, as received; empty when there is none.
std::string ErrorOf(const std::string& body);

// The error code of an answer as it may be logged: a known code, "other", or empty.
std::string LoggableError(const std::string& body);

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_SYNCTRANSPORT_H
