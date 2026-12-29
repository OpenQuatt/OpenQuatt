from importlib import resources, util
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command


ROOT = Path(__file__).resolve().parents[2]
SPEC = util.spec_from_file_location(
    "httpd_stream_source", ROOT / "components/web_server_base/httpd_stream_source.py"
)
PATCH = util.module_from_spec(SPEC)
SPEC.loader.exec_module(PATCH)


class HttpdStreamSourceTest(unittest.TestCase):
    def test_close_only_marks_the_registered_stream_and_unlinks_on_destroy(self):
        upstream = resources.files("esphome.components.web_server_idf")
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            core = SimpleNamespace(relative_src_path=lambda *parts: root)
            sdk = {name: upstream.joinpath(name).read_text() for name in ("web_server_idf.cpp", "web_server_idf.h")}
            for name, text in sdk.items():
                (root / name).write_text(text)

            PATCH.patch_httpd_stream(core)
            patched = {name: (root / name).read_text() for name in sdk}
            PATCH.patch_httpd_stream(core)
            self.assertEqual(patched, {name: (root / name).read_text() for name in sdk})

            cpp = patched["web_server_idf.cpp"]
            registration = cpp.split("  this->hd_ = req->handle;\n", 1)[1].split(
                "  // Use non-blocking send", 1
            )[0]
            close = cpp[cpp.index("void AsyncStreamResponse::socket_closing("):cpp.index("void AsyncStreamResponse::close()")]
            header = patched["web_server_idf.h"]
            fields = header[header.index("  inline static AsyncStreamResponse *registered_streams_"):].split(
                "  // Main-loop only", 1
            )[0]
            source = root / "stream.cpp"
            source.write_text(PRELUDE + fields + "};\n" + close + """
void AsyncStreamResponse::attach(httpd_req_t *req, int fd) {
  this->hd_ = req->handle;
""" + registration + "}\n" + CASES)
            output = root / "stream"
            subprocess.run(
                compiler_command("-std=c++20", str(source), "-o", str(output)),
                check=True, timeout=COMPILE_TIMEOUT_SECONDS,
            )
            subprocess.run([str(output)], check=True, timeout=RUN_TIMEOUT_SECONDS)

            (root / "web_server_idf.h").write_text(sdk["web_server_idf.h"])
            with self.assertRaisesRegex(RuntimeError, "Unexpected ESPHome HTTPD stream sources"):
                PATCH.patch_httpd_stream(core)
            self.assertEqual((root / "web_server_idf.cpp").read_text(), patched["web_server_idf.cpp"])


PRELUDE = r"""
#include <atomic>
#include <cassert>
#include <map>
#include <mutex>
#include <utility>

using httpd_handle_t = int;
struct httpd_req_t { httpd_handle_t handle; };
using Mutex = std::mutex;
using LockGuard = std::lock_guard<Mutex>;
static Mutex stream_send_mutex;
static std::map<std::pair<httpd_handle_t, int>, void *> contexts;
static void *httpd_sess_get_ctx(httpd_handle_t server, int fd) {
  return contexts[{server, fd}];
}
#define ESP_LOGD(tag, format, fd) static_cast<void>(fd)

class AsyncStreamResponse {
 public:
  void attach(httpd_req_t *req, int fd);
  static void socket_closing(httpd_handle_t hd, int fd);
  static void destroy(void *ptr);
  httpd_handle_t hd_{};
  std::atomic<int> fd_{};
"""


CASES = r"""
int main() {
  httpd_req_t primary{1};
  httpd_req_t secondary{2};
  AsyncStreamResponse first;
  AsyncStreamResponse second;
  int ordinary_context = 42;
  contexts[{1, 21}] = &first;
  contexts[{2, 21}] = &second;
  first.attach(&primary, 21);
  second.attach(&secondary, 21);

  contexts[{1, 20}] = &ordinary_context;
  AsyncStreamResponse::socket_closing(1, 20);
  assert(ordinary_context == 42 && !first.socket_closed_ && !second.socket_closed_);

  contexts[{1, 21}] = &ordinary_context;
  AsyncStreamResponse::socket_closing(1, 21);
  assert(!first.socket_closed_ && !second.socket_closed_);

  contexts[{1, 21}] = &first;
  AsyncStreamResponse::socket_closing(1, 21);
  assert(first.socket_closed_ && !second.socket_closed_);
  AsyncStreamResponse::destroy(&first);
  assert(first.fd_ == 0);
  assert(AsyncStreamResponse::registered_streams_ == &second && second.registered_next_ == nullptr);
  AsyncStreamResponse::socket_closing(2, 21);
  assert(second.socket_closed_);
  AsyncStreamResponse::destroy(&second);
  assert(AsyncStreamResponse::registered_streams_ == nullptr);
}
"""
