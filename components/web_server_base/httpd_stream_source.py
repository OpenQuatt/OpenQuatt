"""Restrict ESPHome 2026.12.1's HTTPD close callback to its own stream sessions."""

from esphome.helpers import write_file_if_changed


_BEGIN = """void AsyncStreamResponse::begin("""
_HEAD = """  this->hd_ = req->handle;
  this->fd_.store(fd);

  // Use non-blocking send to prevent watchdog timeouts when TCP buffers are full"""
_REGISTER = """  this->hd_ = req->handle;
  {
    LockGuard guard{stream_send_mutex};
    this->registered_next_ = registered_streams_;
    registered_streams_ = this;
    this->fd_.store(fd);
  }

  // Use non-blocking send to prevent watchdog timeouts when TCP buffers are full"""
_MUTEX = """// Held around a stream's ownership check and send, and while its socket is marked closed.
// Created at boot, so no allocation can fail once requests arrive.
static Mutex stream_send_mutex;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

"""
_CLOSE = """  // Only streams set a session context
  auto *rsp = static_cast<AsyncStreamResponse *>(httpd_sess_get_ctx(hd, fd));
  if (rsp == nullptr)
    return;
  LockGuard guard{stream_send_mutex};
  rsp->socket_closed_ = true;
"""
_CLOSE_REGISTERED = """  // Other handlers also own HTTPD contexts. Compare the opaque pointer before using it.
  LockGuard guard{stream_send_mutex};
  const void *context = httpd_sess_get_ctx(hd, fd);
  for (auto *rsp = registered_streams_; rsp != nullptr; rsp = rsp->registered_next_) {
    if (context == rsp && rsp->hd_ == hd && rsp->fd_.load() == fd) {
      rsp->socket_closed_ = true;
      return;
    }
  }
"""
_DESTROY = """  int fd = rsp->fd_.exchange(0);  // Atomically get and clear fd"""
_UNREGISTER = """  int fd;
  {
    LockGuard guard{stream_send_mutex};
    auto **entry = &registered_streams_;
    while (*entry != nullptr && *entry != rsp)
      entry = &(*entry)->registered_next_;
    if (*entry == rsp)
      *entry = rsp->registered_next_;
    // Publishing fd == 0 lets the main loop delete the response. Do not touch it again.
    fd = rsp->fd_.exchange(0);
  }"""
_FIELDS = """  // Guarded by the stream send mutex
  bool socket_closed_{false};"""
_REGISTRY = """  // Guarded by the stream send mutex
  inline static AsyncStreamResponse *registered_streams_{nullptr};
  AsyncStreamResponse *registered_next_{nullptr};
  bool socket_closed_{false};"""


def patch_httpd_stream(core) -> None:
    directory = core.relative_src_path("esphome", "components", "web_server_idf")
    cpp = directory / "web_server_idf.cpp"
    header = directory / "web_server_idf.h"
    source = cpp.read_text(encoding="utf-8")
    declarations = header.read_text(encoding="utf-8")
    if (
        all(source.count(fragment) == 1 for fragment in (_MUTEX + _BEGIN, _REGISTER, _CLOSE_REGISTERED, _UNREGISTER))
        and declarations.count(_REGISTRY) == 1
    ):
        return
    if (
        any(source.count(fragment) != 1 for fragment in (_BEGIN, _MUTEX, _HEAD, _CLOSE, _DESTROY))
        or declarations.count(_FIELDS) != 1
    ):
        raise RuntimeError("Unexpected ESPHome HTTPD stream sources. Review session ownership before building.")
    source = source.replace(_MUTEX, "").replace(_BEGIN, _MUTEX + _BEGIN)
    source = source.replace(_HEAD, _REGISTER).replace(_CLOSE, _CLOSE_REGISTERED).replace(_DESTROY, _UNREGISTER)
    write_file_if_changed(cpp, source)
    write_file_if_changed(header, declarations.replace(_FIELDS, _REGISTRY))
