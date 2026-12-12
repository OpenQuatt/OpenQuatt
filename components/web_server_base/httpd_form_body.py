"""Read complete URL-encoded POST bodies with the ESPHome 2026.11.1 HTTPD backend."""

from functools import wraps
from pathlib import Path
import tempfile


_KEY = "openquatt_httpd_form_body"
_ORIGINAL = """    const int ret = httpd_req_recv(r, &post_query[0], r->content_len + 1);
    if (ret <= 0) {  // 0 return value indicates connection closed
      if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
        httpd_resp_send_err(r, HTTPD_408_REQ_TIMEOUT, nullptr);
        return ESP_ERR_TIMEOUT;
      }
      httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, nullptr);
      return ESP_FAIL;
    }
"""
_REPLACEMENT = """    // A positive recv may contain only part of the form.
    for (size_t offset = 0; offset < post_query.size();) {
      const int ret = httpd_req_recv(r, post_query.data() + offset, post_query.size() - offset);
      if (ret <= 0) {  // 0 return value indicates connection closed
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
          httpd_resp_send_err(r, HTTPD_408_REQ_TIMEOUT, nullptr);
          return ESP_ERR_TIMEOUT;
        }
        httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, nullptr);
        return ESP_FAIL;
      }
      offset += static_cast<size_t>(ret);
    }
"""


def _patch_generated_source(core) -> None:
    path = Path(core.relative_src_path("esphome", "components", "web_server_idf", "web_server_idf.cpp"))
    source = path.read_text(encoding="utf-8")
    if source.count(_REPLACEMENT) == 1 and _ORIGINAL not in source:
        return
    if source.count(_ORIGINAL) != 1 or _REPLACEMENT in source:
        raise RuntimeError("OpenQuatt HTTPD form fix: unexpected web_server_idf.cpp in the pinned ESPHome build.")
    # Replace the generated file so an ESPHome source hard link is left untouched.
    temporary_path = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temporary:
            temporary_path = Path(temporary.name)
            temporary.write(source.replace(_ORIGINAL, _REPLACEMENT, 1).encode("utf-8"))
        temporary_path.replace(path)
    finally:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)


def install_httpd_form_body_patch(core, writer) -> None:
    core.data[_KEY] = True
    if getattr(writer.copy_src_tree, _KEY, False):
        return
    original = writer.copy_src_tree

    @wraps(original)
    def copy_src_tree(*args, **kwargs):
        result = original(*args, **kwargs)
        if core.data.get(_KEY, False):
            _patch_generated_source(core)
        return result

    setattr(copy_src_tree, _KEY, True)
    writer.copy_src_tree = copy_src_tree
