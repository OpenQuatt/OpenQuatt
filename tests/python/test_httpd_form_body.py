from importlib import resources, util
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ("esphome", "components", "web_server_idf", "web_server_idf.cpp")


class HttpdFormBodyTest(unittest.TestCase):
    def test_fragmented_form_and_incomplete_body(self) -> None:
        spec = util.spec_from_file_location("httpd_form_body", ROOT / "components/web_server_base/httpd_form_body.py")
        patch = util.module_from_spec(spec)
        spec.loader.exec_module(patch)
        original = resources.files("esphome.components.web_server_idf").joinpath(SOURCE[-1]).read_bytes()

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            installed = root / "installed.cpp"
            installed.write_bytes(original)
            core = SimpleNamespace(data={}, relative_src_path=lambda *parts: root.joinpath("build", *parts))
            generated = core.relative_src_path(*SOURCE)
            generated.parent.mkdir(parents=True)

            def copy_sources():
                generated.unlink(missing_ok=True)
                generated.hardlink_to(installed)

            writer = SimpleNamespace(copy_src_tree=copy_sources)
            patch.install_httpd_form_body_patch(core, writer)
            writer.copy_src_tree()
            patched = generated.read_text()
            self.assertIn(patch._REPLACEMENT, patched)
            self.assertEqual(installed.read_bytes(), original)
            patch._patch_generated_source(core)
            self.assertEqual(generated.read_text(), patched)
            core.data.clear()
            writer.copy_src_tree()
            self.assertEqual(generated.read_bytes(), original)

            # Run the actual patched receive block with short reads, a timeout and EOF.
            start = patched.index("    post_query.resize(r->content_len);")
            end = patched.index("\n  }\n\n  AsyncWebServerRequest req", start)
            cpp = root / "form.cpp"
            cpp.write_text(CPP_SETUP + patched[start:end] + CPP_CASES)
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

int handle_form(FakeRequest *r) {
  std::string post_query;
  if (r->content_len > 0) {
"""

CPP_CASES = r"""
  }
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
