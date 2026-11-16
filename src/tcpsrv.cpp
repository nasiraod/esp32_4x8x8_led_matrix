#include "tcpsrv.h"
#include "config.h"
#include "commands.h"
#include <WiFi.h>

// ---------------------------------------------------------------------------
// TCP control, as docs/REMOTE-CONTROL.md specifies it:
//   - port 23, one command per line, one reply line (CRLF) per command
//   - ONE client at a time: a new connection replaces the old one
//   - closed after 5 minutes with nothing received
//   - telnet IAC bytes are ignored and never answered
//   - no greeting: the only thing sent is a command's reply, so a script that
//     reads one line per command is never off by one
// ---------------------------------------------------------------------------

#define TCP_IDLE_MS 300000UL     // 5 minutes

namespace Tcp {

static WiFiServer server(TCP_PORT);
static WiFiClient client;
static String     buf;
static bool       started = false;
static uint32_t   lastRx  = 0;

// A real telnet client opens with IAC negotiation: 0xFF, a command, an option.
// Left in, those bytes get glued onto the first command ("help" arrives as
// FF FD <opt> "help" and never compares equal). We strip them and say nothing
// back - the spec forbids answering, and a client that hears no reply simply
// carries on with its defaults.
#define TN_IAC   255
#define TN_SB    250
#define TN_SE    240
#define TN_WILL  251
#define TN_DONT  254

enum TState : uint8_t { T_TEXT, T_IAC, T_OPT, T_SUB, T_SUB_IAC };
static uint8_t tState = T_TEXT;

static void resetClient() {
  buf    = "";
  tState = T_TEXT;
  lastRx = millis();
}

void begin() {
  if (started) return;
  server.begin();
  server.setNoDelay(true);
  started = true;
}

void tick() {
  if (!started) return;

  // The listener is bound to every interface, so this works while the config
  // portal's AP is up as well as on the client network. A newcomer takes over.
  if (server.hasClient()) {
    WiFiClient incoming = server.accept();
    if (client) client.stop();
    client = incoming;
    resetClient();
  }

  if (!client) return;
  if (!client.connected()) { client.stop(); return; }

  if ((uint32_t)(millis() - lastRx) > TCP_IDLE_MS) { client.stop(); return; }

  while (client.available()) {
    const uint8_t b = (uint8_t)client.read();
    lastRx = millis();

    switch (tState) {
      case T_IAC:
        if      (b == TN_IAC) tState = T_TEXT;                      // escaped 0xFF: drop it
        else if (b == TN_SB)  tState = T_SUB;
        else if (b >= TN_WILL && b <= TN_DONT) tState = T_OPT;      // WILL/WONT/DO/DONT <opt>
        else                  tState = T_TEXT;                      // two-byte command
        continue;

      case T_OPT:      tState = T_TEXT;  continue;                  // the option byte: ignore
      case T_SUB:      if (b == TN_IAC) tState = T_SUB_IAC;  continue;
      case T_SUB_IAC:  tState = (b == TN_SE) ? T_TEXT : T_SUB;  continue;
      default:         break;
    }

    if (b == TN_IAC) { tState = T_IAC; continue; }

    const char c = (char)b;
    if (c == '\n' || c == '\r') {
      if (buf.length()) {
        const String reply = Cmd::handle(buf, Cmd::SRC_NET);
        if (reply.length()) client.println(reply);                  // CRLF-terminated
        buf = "";
      }
    } else if (c >= 0x20 && c < 0x7F && buf.length() < 512) {
      buf += c;                // printable ASCII only - drop stray control bytes
    }
  }
}

}  // namespace Tcp
