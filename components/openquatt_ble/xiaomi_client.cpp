#include "xiaomi_client.h"

#include <mutex>
#include "esphome/core/hal.h"

extern "C" {
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "os/os_mbuf.h"
}

namespace esphome::openquatt_ble {
namespace {
constexpr ble_uuid128_t SERVICE =
    BLE_UUID128_INIT(0xa6, 0xa3, 0x7d, 0x99, 0xf2, 0x6f, 0x1a, 0x8a, 0x0c, 0x4b, 0x0a, 0x7a, 0xb0, 0xcc, 0xe0, 0xeb);
constexpr ble_uuid128_t VALUE =
    BLE_UUID128_INIT(0xa6, 0xa3, 0x7d, 0x99, 0xf2, 0x6f, 0x1a, 0x8a, 0x0c, 0x4b, 0x0a, 0x7a, 0xc1, 0xcc, 0xe0, 0xeb);
constexpr uint32_t CONNECT_MS = 12000;
constexpr uint32_t STEP_MS = 5000;

enum class Step : uint8_t {
  Idle,
  Connecting,
  Service,
  AwaitService,
  Characteristic,
  AwaitCharacteristic,
  Read,
  AwaitRead,
  Close,
  Closing,
  Done
};

struct Session {
  Step step{Step::Idle};
  uint16_t connection{BLE_HS_CONN_HANDLE_NONE}, start{}, end{};
  uint32_t since{};
  bool retried_close{};
  XiaomiResult result{};
};
std::mutex guard;
Session session;
uintptr_t generation{};

bool current(void* token, uint16_t conn, Step expected) {
  return uintptr_t(token) == generation && session.connection == conn && session.step == expected;
}

// No NimBLE calls under the application lock. Late completions retain their
// immutable attempt number even if NimBLE reuses a connection handle.
int gap(ble_gap_event* e, void* token) {
  std::lock_guard lock(guard);
  if (e->type == BLE_GAP_EVENT_CONNECT) {
    if (uintptr_t(token) != generation ||
        (session.step != Step::Connecting && session.step != Step::Close && session.step != Step::Closing))
      return 0;
    if (e->connect.status) {
      session.step = Step::Done;
    } else {
      session.connection = e->connect.conn_handle;
      if (session.step != Step::Connecting)
        session.step = Step::Close;
      else
        session.step = session.result.handle ? Step::Read : Step::Service;
    }
  } else if (e->type == BLE_GAP_EVENT_DISCONNECT && uintptr_t(token) == generation &&
             session.connection == e->disconnect.conn.conn_handle) {
    session.step = Step::Done;
  }
  return 0;
}

int service(uint16_t conn, const ble_gatt_error* err, const ble_gatt_svc* svc, void* token) {
  std::lock_guard lock(guard);
  if (!current(token, conn, Step::AwaitService)) return 0;
  if (!err->status && svc && !session.start && svc->start_handle) {
    session.start = svc->start_handle;
    session.end = svc->end_handle;
  } else {
    session.step = (err->status == BLE_HS_EDONE && session.start && session.start <= session.end) ? Step::Characteristic
                                                                                                  : Step::Close;
  }
  return 0;
}
int characteristic(uint16_t conn, const ble_gatt_error* err, const ble_gatt_chr* ch, void* token) {
  std::lock_guard lock(guard);
  if (!current(token, conn, Step::AwaitCharacteristic)) return 0;
  if (!err->status && ch && (ch->properties & BLE_GATT_CHR_PROP_READ) && !session.result.handle &&
      ch->val_handle > session.start && ch->val_handle <= session.end) {
    session.result.handle = ch->val_handle;
  } else {
    session.step = err->status == BLE_HS_EDONE && session.result.handle ? Step::Read : Step::Close;
  }
  return 0;
}
int reading(uint16_t conn, const ble_gatt_error* err, ble_gatt_attr* attr, void* token) {
  std::lock_guard lock(guard);
  if (!current(token, conn, Step::AwaitRead)) return 0;
  auto& r = session.result;
  if (!err->status && attr && attr->handle == r.handle && attr->om && OS_MBUF_PKTLEN(attr->om) == r.payload.size() &&
      os_mbuf_copydata(attr->om, 0, r.payload.size(), r.payload.data()) == 0) {
    r.received_at = millis();
    r.valid = true;
  }
  session.step = Step::Close;
  return 0;
}
}  // namespace

bool XiaomiClient::busy() {
  std::lock_guard lock(guard);
  return session.step != Step::Idle;
}

void XiaomiClient::cancel() {
  std::lock_guard lock(guard);
  session.result.valid = false;
  if (session.step != Step::Idle && session.step != Step::Done && session.step != Step::Closing)
    session.step = Step::Close;
}

void XiaomiClient::reset() {
  std::lock_guard lock(guard);
  ++generation;
  session = {};
}

bool XiaomiClient::begin(uint64_t mac, int8_t rssi, uint16_t cached_handle, uint32_t now) {
  uint8_t own{};
  if (ble_hs_id_infer_auto(0, &own) != 0) return false;
  ble_addr_t peer{};
  peer.type = BLE_ADDR_PUBLIC;
  for (size_t i = 0; i < 6; ++i) peer.val[i] = uint8_t(mac >> (8 * i));
  std::unique_lock lock(guard);
  if (session.step != Step::Idle) return false;
  session.step = Step::Connecting;
  session.since = now;
  session.result.mac = mac;
  session.result.rssi = rssi;
  session.result.handle = cached_handle;
  void* token = reinterpret_cast<void*>(++generation);
  lock.unlock();
  const int rc = ble_gap_connect(own, &peer, CONNECT_MS, nullptr, gap, token);
  lock.lock();
  if (uintptr_t(token) != generation) {
    // A host reset between unlock and dispatch can leave an orphaned
    // connection on the resynced host. Never terminate a recycled handle.
    lock.unlock();
    if (!rc) ble_hs_sched_reset(BLE_HS_ETIMEOUT_HCI);
    return false;
  }
  if (rc && session.step == Step::Connecting) session.step = Step::Done;
  return true;
}

bool XiaomiClient::poll(uint32_t now, XiaomiResult& result) {
  std::unique_lock lock(guard);
  if (session.step == Step::Idle) return false;
  if (session.step == Step::Done) {
    result = session.result;
    session = {};
    return true;
  }
  const auto conn = session.connection;
  auto op = session.step;
  auto token = reinterpret_cast<void*>(generation);
  const uint16_t start = session.start, end = session.end, handle = session.result.handle;
  switch (op) {
    case Step::Service:
      session.step = Step::AwaitService;
      break;
    case Step::Characteristic:
      session.step = Step::AwaitCharacteristic;
      break;
    case Step::Read:
      session.step = Step::AwaitRead;
      break;
    case Step::Close:
      session.step = Step::Closing;
      break;
    default:
      if (now - session.since < (op == Step::Connecting ? CONNECT_MS + 500 : STEP_MS)) return false;
      if (op == Step::Closing) {
        // A missing disconnect acknowledgement must not suspend passive reception indefinitely.
        // Retry once, then let the host release its connection and resync the scanner.
        if (session.retried_close) {
          session.since = now;
          lock.unlock();
          ble_hs_sched_reset(BLE_HS_ETIMEOUT_HCI);
          return false;
        }
        session.retried_close = true;
      }
      op = Step::Close;
      session.step = Step::Closing;
      break;
  }
  session.since = now;
  lock.unlock();
  int rc = 0;
  switch (op) {
    case Step::Service:
      rc = ble_gattc_disc_svc_by_uuid(conn, &SERVICE.u, service, token);
      break;
    case Step::Characteristic:
      rc = ble_gattc_disc_chrs_by_uuid(conn, start, end, &VALUE.u, characteristic, token);
      break;
    case Step::Read:
      rc = ble_gattc_read(conn, handle, reading, token);
      break;
    case Step::Close:
      rc =
          conn == BLE_HS_CONN_HANDLE_NONE ? ble_gap_conn_cancel() : ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
      break;
    default:
      break;
  }
  if (rc) {
    lock.lock();
    if (uintptr_t(token) == generation && session.connection == conn && session.step != Step::Done) {
      if (op != Step::Close)
        session.step = Step::Close;
      else if (rc == BLE_HS_ENOTCONN && conn != BLE_HS_CONN_HANDLE_NONE)
        session.step = Step::Done;
    }
  }
  return false;
}
}  // namespace esphome::openquatt_ble
