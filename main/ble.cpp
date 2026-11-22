// Bluetooth LE: un servizio con due caratteristiche, una per verso (come una porta seriale).
//
//   servizio          8c5f0001-3b2a-4c1d-9e7f-51a6c0de0001
//   app -> Capsule    8c5f0002-...   (scrittura, con o senza risposta)
//   Capsule -> app    8c5f0003-...   (notifiche)
//
// Qui passano solo pacchetti: come si compongono in messaggi e chi può dare ordini è scritto in
// components/qk_core (link/frame.h, link/session.h). Non si usa l'abbinamento del sistema operativo.
#include <atomic>
#include <cstring>

#include "app.h"
#include "esp_log.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "qk/link/frame.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

namespace qk::app::ble {

namespace {
const char* TAG = "bluetooth";

// Gli UUID a 128 bit in NimBLE si scrivono dal byte meno significativo.
#define QK_UUID(n) \
  BLE_UUID128_INIT(0x01, 0x00, 0xde, 0xc0, 0xa6, 0x51, 0x7f, 0x9e, 0x1d, 0x4c, 0x2a, 0x3b, n, 0x00, 0x5f, 0x8c)
const ble_uuid128_t kServiceUuid = QK_UUID(0x01);
const ble_uuid128_t kRxUuid = QK_UUID(0x02);
const ble_uuid128_t kTxUuid = QK_UUID(0x03);

constexpr uint16_t kNoConnection = BLE_HS_CONN_HANDLE_NONE;

std::atomic<bool> g_active{false};
std::atomic<uint16_t> g_conn{kNoConnection};
std::atomic<bool> g_subscribed{false};
uint16_t g_tx_handle = 0;
uint8_t g_own_addr_type = 0;
uint8_t g_tx_seq = 0;
link::Reassembler g_rx;
char g_name[20] = "Quacky";

struct ble_gatt_chr_def g_characteristics[3];
struct ble_gatt_svc_def g_services[2];

void advertise();

int on_access(uint16_t, uint16_t, struct ble_gatt_access_ctxt* ctxt, void*) {
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
  uint8_t packet[517];
  uint16_t len = 0;
  if (ble_hs_mbuf_to_flat(ctxt->om, packet, sizeof(packet), &len) != 0) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  switch (g_rx.feed(packet, len)) {
    case link::Reassembler::Result::Complete:
      link_submit_ble(g_rx.message());
      g_rx.reset();
      break;
    case link::Reassembler::Result::Error:
      ESP_LOGW(TAG, "pacchetto fuori sequenza: messaggio scartato");
      break;
    case link::Reassembler::Result::Incomplete:
      break;
  }
  return 0;
}

int on_gap_event(struct ble_gap_event* event, void*) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        g_conn = event->connect.conn_handle;
        g_subscribed = false;
        g_tx_seq = 0;
        g_rx.reset();
        ESP_LOGI(TAG, "app collegata");
      } else {
        advertise();
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      g_conn = kNoConnection;
      g_subscribed = false;
      link_ble_disconnected();
      ESP_LOGI(TAG, "app scollegata");
      if (g_active) advertise();
      break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
      if (g_active) advertise();
      break;
    case BLE_GAP_EVENT_SUBSCRIBE:
      if (event->subscribe.attr_handle == g_tx_handle) g_subscribed = event->subscribe.cur_notify;
      break;
    default:
      break;
  }
  return 0;
}

void advertise() {
  struct ble_hs_adv_fields fields = {};
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.uuids128 = &kServiceUuid;
  fields.num_uuids128 = 1;
  fields.uuids128_is_complete = 1;
  if (ble_gap_adv_set_fields(&fields) != 0) return;

  struct ble_hs_adv_fields response = {};
  response.name = reinterpret_cast<const uint8_t*>(g_name);
  response.name_len = uint8_t(std::strlen(g_name));
  response.name_is_complete = 1;
  ble_gap_adv_rsp_set_fields(&response);

  struct ble_gap_adv_params params = {};
  params.conn_mode = BLE_GAP_CONN_MODE_UND;
  params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  const int rc = ble_gap_adv_start(g_own_addr_type, nullptr, BLE_HS_FOREVER, &params, on_gap_event, nullptr);
  if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "annuncio non avviato: %d", rc);
}

void on_sync() {
  if (ble_hs_id_infer_auto(0, &g_own_addr_type) != 0) {
    ESP_LOGE(TAG, "nessun indirizzo Bluetooth");
    return;
  }
  advertise();
}

void host_task(void*) {
  nimble_port_run();  // ritorna solo dopo nimble_port_stop
  nimble_port_freertos_deinit();
}

}  // namespace

bool start() {
  if (g_active) return true;
  if (nimble_port_init() != ESP_OK) {
    ESP_LOGE(TAG, "Bluetooth non avviato");
    return false;
  }
  // "Quacky-A1B2": le ultime quattro cifre dell'identificativo, per riconoscere la propria Capsule.
  const std::string id = device_id();
  std::snprintf(g_name, sizeof(g_name), "Quacky-%.4s", id.size() >= 4 ? id.c_str() + id.size() - 4 : "0000");

  std::memset(g_characteristics, 0, sizeof(g_characteristics));
  g_characteristics[0].uuid = &kRxUuid.u;
  g_characteristics[0].access_cb = on_access;
  g_characteristics[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP;
  g_characteristics[1].uuid = &kTxUuid.u;
  g_characteristics[1].access_cb = on_access;
  g_characteristics[1].flags = BLE_GATT_CHR_F_NOTIFY;
  g_characteristics[1].val_handle = &g_tx_handle;
  std::memset(g_services, 0, sizeof(g_services));
  g_services[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
  g_services[0].uuid = &kServiceUuid.u;
  g_services[0].characteristics = g_characteristics;

  ble_hs_cfg.sync_cb = on_sync;
  ble_svc_gap_init();
  ble_svc_gatt_init();
  if (ble_gatts_count_cfg(g_services) != 0 || ble_gatts_add_svcs(g_services) != 0) {
    ESP_LOGE(TAG, "servizio non registrato");
    nimble_port_deinit();
    return false;
  }
  ble_svc_gap_device_name_set(g_name);
  g_active = true;
  nimble_port_freertos_init(host_task);
  ESP_LOGI(TAG, "in attesa dell'app come %s", g_name);
  return true;
}

void stop() {
  if (!g_active) return;
  g_active = false;
  if (nimble_port_stop() == 0) nimble_port_deinit();
  g_conn = kNoConnection;
  g_subscribed = false;
  link_ble_disconnected();
}

bool active() { return g_active; }
bool connected() { return g_conn != kNoConnection; }

void disconnect() {
  const uint16_t conn = g_conn;
  if (conn != kNoConnection) ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
}

bool send(const std::vector<uint8_t>& message) {
  const uint16_t conn = g_conn;
  if (conn == kNoConnection || !g_subscribed) return false;
  // Una notifica porta al più MTU - 3 byte.
  const uint16_t mtu = ble_att_mtu(conn);
  const size_t max_packet = mtu > 23 ? size_t(mtu - 3) : 20;
  for (const std::vector<uint8_t>& packet : link::split_message(message.data(), message.size(), max_packet, g_tx_seq)) {
    int rc = BLE_HS_ENOMEM;
    for (int attempt = 0; attempt < 100 && (rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY); ++attempt) {
      struct os_mbuf* om = ble_hs_mbuf_from_flat(packet.data(), uint16_t(packet.size()));
      if (!om) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      rc = ble_gatts_notify_custom(conn, g_tx_handle, om);
      if (rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY) vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (rc != 0) {
      ESP_LOGW(TAG, "notifica non inviata: %d", rc);
      return false;
    }
  }
  return true;
}

}  // namespace qk::app::ble
