// Il collegamento con l'app: una sola attività esegue i comandi, da qualunque strada arrivino.
//
//   USB        righe di testo JSON sulla porta seriale della Capsule (la stessa dei messaggi di
//              diagnostica: le righe del protocollo cominciano con "{")
//   Bluetooth  messaggi cifrati dentro la sessione (qk/link/session.h)
#include <cstdio>
#include <cstring>
#include <string>

#include "app.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

namespace qk::app {

namespace {
const char* TAG = "collegamento";
constexpr size_t kMaxLine = 4096;

enum class Kind : uint8_t { UsbLine, BleMessage, BleDisconnected, Event };

struct Item {
  Kind kind;
  std::vector<uint8_t>* data;  // di proprietà dell'elemento in coda
};

QueueHandle_t g_queue = nullptr;
link::Dispatcher* g_dispatcher = nullptr;
link::Session* g_session = nullptr;
link::Channel g_usb;
link::Channel g_ble;
std::mutex g_out;  // una riga alla volta sulla USB

void usb_write_line(const std::string& line) {
  std::lock_guard<std::mutex> lock(g_out);
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
}

void submit(Kind kind, std::vector<uint8_t>* data) {
  const Item item{kind, data};
  if (!g_queue || xQueueSend(g_queue, &item, pdMS_TO_TICKS(200)) != pdTRUE) {
    delete data;
    ESP_LOGW(TAG, "coda dei comandi piena: richiesta scartata");
  }
}

void handle_ble(const std::vector<uint8_t>& message) {
  std::vector<uint8_t> out;
  switch (g_session->receive(message.data(), message.size(), g_dispatcher->device_info(), out)) {
    case link::Session::Result::Reply:
      ble::send(out);
      break;
    case link::Session::Result::Close:
      ble::send(out);
      vTaskDelay(pdMS_TO_TICKS(100));  // il tempo di far partire l'errore
      ble::disconnect();
      break;
    case link::Session::Result::Command: {
      const std::string request(out.begin(), out.end());
      const std::string response = g_dispatcher->handle(request, g_ble);
      std::vector<uint8_t> sealed;
      if (g_session->seal(response, sealed)) ble::send(sealed);
      break;
    }
  }
}

void worker(void*) {
  for (;;) {
    Item item;
    if (xQueueReceive(g_queue, &item, portMAX_DELAY) != pdTRUE) continue;
    touch_activity();
    switch (item.kind) {
      case Kind::UsbLine: {
        const std::string request(item.data->begin(), item.data->end());
        usb_write_line(g_dispatcher->handle(request, g_usb));
        break;
      }
      case Kind::BleMessage:
        handle_ble(*item.data);
        break;
      case Kind::BleDisconnected:
        g_session->reset();
        break;
      case Kind::Event: {
        const std::string event(item.data->begin(), item.data->end());
        usb_write_line(event);
        // Sul Bluetooth solo a chi è autorizzato, e sempre dentro la sessione cifrata.
        if (g_session->authorized() && ble::connected()) {
          std::vector<uint8_t> sealed;
          if (g_session->seal(event, sealed)) ble::send(sealed);
        }
        break;
      }
    }
    delete item.data;
  }
}

void console(void*) {
  std::vector<uint8_t>* line = new std::vector<uint8_t>();
  bool overflow = false;
  uint8_t buf[128];
  for (;;) {
    const int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(1000));
    for (int i = 0; i < n; ++i) {
      const uint8_t ch = buf[i];
      if (ch == '\r') continue;
      if (ch != '\n') {
        if (line->size() < kMaxLine) {
          line->push_back(ch);
        } else {
          overflow = true;
        }
        continue;
      }
      // Fine riga: vale solo se è un oggetto JSON; il resto (tasti premuti per sbaglio) si ignora.
      if (!overflow && !line->empty() && line->front() == '{') {
        submit(Kind::UsbLine, line);
        line = new std::vector<uint8_t>();
      } else {
        line->clear();
      }
      overflow = false;
    }
  }
}

}  // namespace

void link_start(link::Dispatcher& dispatcher) {
  Context& c = ctx();
  g_dispatcher = &dispatcher;
  g_session = new link::Session(c.crypto, c.keys);
  g_usb.transport = link::Transport::Usb;
  g_ble.transport = link::Transport::Ble;
  g_ble.session = g_session;
  g_queue = xQueueCreate(8, sizeof(Item));

  // La USB nativa dell'ESP32-S3 fa da porta seriale: con il driver installato le scritture non
  // bloccano quando nessuno ascolta.
  usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
  usb.rx_buffer_size = 2048;
  usb.tx_buffer_size = 2048;
  if (usb_serial_jtag_driver_install(&usb) == ESP_OK) {
    usb_serial_jtag_vfs_use_driver();
    xTaskCreate(console, "console", 3072, nullptr, 5, nullptr);
  } else {
    ESP_LOGW(TAG, "console USB non disponibile");
  }
  // Le prove del WiFi e lo scambio di chiavi chiedono parecchia pila.
  xTaskCreate(worker, "collegamento", 12288, nullptr, 5, nullptr);
}

void link_submit_ble(std::vector<uint8_t> message) {
  submit(Kind::BleMessage, new std::vector<uint8_t>(std::move(message)));
}

void link_ble_disconnected() { submit(Kind::BleDisconnected, nullptr); }

void link_broadcast(const std::string& json_event) {
  // Passa dalla stessa coda dei comandi: la sessione cifrata la tocca una sola attività.
  submit(Kind::Event, new std::vector<uint8_t>(json_event.begin(), json_event.end()));
}

}  // namespace qk::app
