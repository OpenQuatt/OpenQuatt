from importlib import resources
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command


class HttpdFormBodyTest(unittest.TestCase):
    def test_fragmented_form_and_incomplete_body(self) -> None:
        source = resources.files("esphome.components.web_server_idf").joinpath("web_server_idf.cpp").read_text()
        # Exercise the pinned SDK's receive loop and error handler, including short reads.
        helper = source.index("static esp_err_t send_recv_error(")
        helper_end = source.index("\n}", helper) + 2
        start = source.index("  std::string post_query;")
        end = source.index("\n  AsyncWebServerRequest req(r, std::move(post_query))", start)
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            cpp = root / "form.cpp"
            cpp.write_text(CPP_SETUP + source[helper:helper_end] + CPP_HANDLER + source[start:end] + CPP_CASES)
            binary = root / "form"
            subprocess.run(compiler_command(str(cpp), "-o", str(binary)), check=True, timeout=COMPILE_TIMEOUT_SECONDS)
            subprocess.run([str(binary)], check=True, timeout=RUN_TIMEOUT_SECONDS)


CPP_SETUP = r"""
#include <cassert>
#include <cstring>
#include <string>
#include <vector>

constexpr int HTTPD_408_REQ_TIMEOUT = 408;
constexpr int HTTPD_400_BAD_REQUEST = 400;
constexpr int HTTPD_SOCK_ERR_TIMEOUT = -3;
constexpr int ESP_ERR_TIMEOUT = -3;
constexpr int ESP_FAIL = -1;

struct FakeRequest {
  std::string body;
  std::vector<int> reads;
  size_t content_len = body.size();
  size_t received = 0;
  size_t calls = 0;
  int status = 200;
  std::string dispatched;
};

int httpd_req_recv(FakeRequest *r, char *out, size_t remaining) {
  assert(remaining == r->content_len - r->received);
  const int count = r->reads.at(r->calls++);
  if (count > 0) {
    assert(static_cast<size_t>(count) <= remaining);
    std::memcpy(out, r->body.data() + r->received, count);
    r->received += count;
  }
  return count;
}

void httpd_resp_send_err(FakeRequest *r, int status, void *) { r->status = status; }

using esp_err_t = int;
using httpd_req_t = FakeRequest;
"""

CPP_HANDLER = r"""
int handle_form(FakeRequest *r) {
"""

CPP_CASES = r"""
  r->dispatched = post_query;
  return 0;
}

int main() {
  const std::string body = "detail=state&entities=outside%09sensor%09Outside%20temperature";
  FakeRequest fragmented{body, {7, 18, static_cast<int>(body.size() - 25)}, body.size(), 0, 0, 200, {}};
  assert(handle_form(&fragmented) == 0 && fragmented.dispatched == body && fragmented.calls == 3);
  for (const int failure : {HTTPD_SOCK_ERR_TIMEOUT, 0, -2}) {
    FakeRequest incomplete{body, {25, failure}, body.size(), 0, 0, 200, {}};
    assert(handle_form(&incomplete) == (failure == HTTPD_SOCK_ERR_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_FAIL));
    assert(incomplete.status == (failure == HTTPD_SOCK_ERR_TIMEOUT ? 408 : 400));
    assert(incomplete.dispatched.empty() && incomplete.calls == 2);
  }
}
"""


if __name__ == "__main__":
    unittest.main()
