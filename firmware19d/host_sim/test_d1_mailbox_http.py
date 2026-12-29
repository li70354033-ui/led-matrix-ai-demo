"""Compile the device HTTP client against fixed in-memory replies. No sockets or IDF."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from .test_d1_power import build


STUB = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "d1_mailbox_http.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

typedef int esp_err_t;
enum { ESP_OK, HTTP_EVENT_ON_HEADER, HTTP_METHOD_POST, HTTP_TRANSPORT_OVER_SSL, ESP_LOG_DEBUG };
typedef struct { int event_id; void *user_data; const char *header_key, *header_value; } esp_http_client_event_t;
typedef struct {
    const char *host, *path;
    int port, method, transport_type, timeout_ms, max_authorization_retries;
    bool disable_auto_redirect, skip_cert_common_name_check;
    esp_err_t (*event_handler)(esp_http_client_event_t *);
    void *user_data;
    int crt_bundle_attach;
} esp_http_client_config_t;
typedef const esp_http_client_config_t *esp_http_client_handle_t;
static char wire[1100];
static int length, status, opened, cleaned;
static const char *mode;
#define esp_crt_bundle_attach 1
#define esp_log_level_get(tag) 0
#define esp_http_client_init(opts) (opts)
#define esp_http_client_set_header(c,k,v) ESP_OK
#define esp_http_client_open(c,n) (opened++, ESP_OK)
#define esp_http_client_write(c,b,n) (strstr((b),"\"idleMinutes\":60}") ? (n) : -1)
#define esp_http_client_get_status_code(c) status
#define esp_http_client_is_complete_data_received(c) (strcmp(mode, "unfinished") != 0)
#define esp_http_client_cleanup(c) ((void)++cleaned)

static int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c) {
    esp_http_client_event_t e = { HTTP_EVENT_ON_HEADER, c->user_data, "Content-Type",
        !strcmp(mode, "json") ? "application/json" : "text/plain; charset=utf-8" };
    c->event_handler(&e);
    if (!strcmp(mode, "chunked") || !strcmp(mode, "unfinished")) {
        e.header_key = "Transfer-Encoding";
        e.header_value = "chunked";
        c->event_handler(&e);
        return 0;
    }
    return length + (!strcmp(mode, "short") ? 1 : 0);
}

static int esp_http_client_read_response(esp_http_client_handle_t c, char *buf, int cap) {
    (void)c;
    int n = length < cap ? length : cap;
    memcpy(buf, wire, (size_t)n);
    return n;
}

#include "d1_mailbox_http.c"

int main(int argc, char **argv) {
    if (argc != 4) return 2;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    mode = argv[2];
    status = atoi(argv[3]);
    length = (int)fread(wire, 1, sizeof(wire), stdin);
    d1_mailbox_config_t cfg = {"offline.dev-hz.cloudbasefunction.cn", ""};
    memset(cfg.token, 'a', 64);
    d1_mailbox_reply_t r;
    memset(&r, 0x5a, sizeof(r));
    bool ok = d1_mailbox_post(&cfg, argv[1], 0, 0, "0123456789abcdef", &r);
    if (opened != 1 || cleaned != 1) return 3;
    if (!ok) return (r.code[0] || r.ttl || r.seq || r.inviting || r.len || r.text[0]) ? 4 : 0;
    printf("%s|%u|%lu|%d|", r.code, r.ttl, (unsigned long)r.seq, (int)r.inviting);
    fwrite(r.text, 1, r.len, stdout);
    return 0;
}
"""


class MailboxHTTPTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="d1-mailbox-http-")
        cls.addClassCleanup(tmp.cleanup)
        root = Path(tmp.name)
        for header in ("esp_crt_bundle.h", "esp_http_client.h", "esp_log_level.h"):
            (root / header).touch()
        if os.name == "nt":
            (root / "strings.h").write_text(
                "#define strcasecmp _stricmp\n#define strncasecmp _strnicmp\n", encoding="ascii")
        fixture = root / "mailbox.c"
        fixture.write_text(STUB, encoding="ascii")
        build(root, fixture)
        cls.app = root / "closed.exe"

    def reply(self, wire, action="sync", mode="fixed", status=200):
        return subprocess.run([self.app, action, mode, str(status)], input=wire, stdout=subprocess.PIPE,
                              cwd=self.app.parent, check=True, timeout=5).stdout

    def test_pair_preserves_leading_zeroes(self):
        self.assertEqual(self.reply(b"P 012345 119", "pair"), b"012345|119|0|1|")
        self.assertEqual(self.reply(b"P 000000 120", "pair"), b"000000|120|0|1|")
        for wire in (b"P 12345 60", b"P 01234x 60", b"P 012345 0", b"P 012345 121", b"N 0"):
            with self.subTest(wire=wire):
                self.assertEqual(self.reply(wire, "pair"), b"")

    def test_no_message_and_utf8_message(self):
        self.assertEqual(self.reply(b"N 0", "cancel"), b"|0|0|0|")
        self.assertEqual(self.reply(b"N 1"), b"|0|0|1|")
        text = "你好".encode()
        self.assertEqual(self.reply(b"M 1 123\n" + text, mode="chunked"), b"|0|123|1|" + text)
        self.assertEqual(self.reply(b"M 0 1\nX"), b"|0|1|0|X")

    def test_message_bounds_and_invalid_frames(self):
        text = "你".encode() * 341 + b"X"
        head = b"M 0 4294967295\n"
        self.assertEqual(self.reply(head + text), b"|0|4294967295|0|" + text)
        for wire in (head + text + b"Y", b"M 0 2\n" + text + b"Y", b"M 0 4294967296\nX",
                     b"M 0 0\nX", b"M 2 1\nX", b"M 0 1", b"M 0 1\n", b"M 0 1\n\xe4\xbd",
                     b"M 0 1\nA\0B", b"M 0 1\nA\n", b"N 2", b"N 0\n", b"P 012345 119"):
            with self.subTest(wire=wire[:22]):
                self.assertEqual(self.reply(wire), b"")

    def test_truncated_redirect_or_wrong_content_type(self):
        for mode, status in (("short", 200), ("unfinished", 200), ("json", 200),
                             ("fixed", 307), ("fixed", 401), ("fixed", 503)):
            with self.subTest(mode=mode, status=status):
                self.assertEqual(self.reply(b"N 0", mode=mode, status=status), b"")
