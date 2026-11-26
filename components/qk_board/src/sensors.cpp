// Batteria (ADC), microfono PDM (I2S) e microSD (SPI + FAT), o in sua vece la memoria interna.
#include "driver/i2s_pdm.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "qk_board/board.h"
#include "sdmmc_cmd.h"
#include "wear_levelling.h"

namespace qk::board {

namespace {
const char* TAG = "scheda";

// --- batteria
adc_oneshot_unit_handle_t g_adc = nullptr;
adc_cali_handle_t g_adc_cali = nullptr;
constexpr adc_channel_t kBatteryChannel = ADC_CHANNEL_5;  // GPIO 6
constexpr int kBatteryDivider = 2;

// --- microfono
i2s_chan_handle_t g_mic = nullptr;

// --- microSD
sdmmc_card_t* g_card = nullptr;
bool g_spi_ready = false;
constexpr spi_host_device_t kSdHost = SPI2_HOST;

// --- memoria interna, quando la microSD manca (partitions.csv)
wl_handle_t g_internal = WL_INVALID_HANDLE;
constexpr const char* kInternalLabel = "riserva";

bool mount_sd() {
  if (!g_spi_ready) {
    spi_bus_config_t bus = {};
    bus.mosi_io_num = pin::kSdMosi;
    bus.miso_io_num = pin::kSdMiso;
    bus.sclk_io_num = pin::kSdClk;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    if (spi_bus_initialize(kSdHost, &bus, SDSPI_DEFAULT_DMA) != ESP_OK) {
      ESP_LOGE(TAG, "bus SPI non avviato");
      return false;
    }
    g_spi_ready = true;
  }
  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = kSdHost;
  host.max_freq_khz = SDMMC_FREQ_DEFAULT;  // 20 MHz: lo reggono tutte le schede
  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.host_id = kSdHost;
  slot.gpio_cs = pin::kSdCs;

  esp_vfs_fat_mount_config_t mount_cfg = {};
  mount_cfg.format_if_mount_failed = false;  // mai formattare da soli: sulla scheda possono esserci note
  mount_cfg.max_files = 4;
  mount_cfg.allocation_unit_size = 16 * 1024;
  const esp_err_t err = esp_vfs_fat_sdspi_mount(storage::kMountPoint, &host, &slot, &mount_cfg, &g_card);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "microSD non montata: %s", esp_err_to_name(err));
    g_card = nullptr;
    return false;
  }
  return true;
}

// FAT con livellamento dell'usura sulla partizione "riserva". La prima volta è vuota e va
// formattata; dopo, un montaggio non riuscito vuol dire un file system rovinato, e ricominciare da
// capo è l'unico modo di tornare a registrare.
bool mount_internal() {
  esp_vfs_fat_mount_config_t mount_cfg = {};
  mount_cfg.format_if_mount_failed = true;
  mount_cfg.max_files = 4;
  mount_cfg.allocation_unit_size = CONFIG_WL_SECTOR_SIZE;
  const esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(storage::kMountPoint, kInternalLabel, &mount_cfg, &g_internal);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "memoria interna non montata: %s", esp_err_to_name(err));
    g_internal = WL_INVALID_HANDLE;
    return false;
  }
  ESP_LOGW(TAG, "niente microSD: le note vanno nella memoria interna");
  return true;
}
}  // namespace

// ------------------------------------------------------------------ batteria

void battery::init() {
  if (g_adc) return;
  adc_oneshot_unit_init_cfg_t unit = {};
  unit.unit_id = ADC_UNIT_1;
  if (adc_oneshot_new_unit(&unit, &g_adc) != ESP_OK) {
    g_adc = nullptr;
    return;
  }
  adc_oneshot_chan_cfg_t channel = {};
  channel.atten = ADC_ATTEN_DB_12;  // fino a circa 3,1 V sul pin: la batteria divisa per due ci sta
  channel.bitwidth = ADC_BITWIDTH_DEFAULT;
  adc_oneshot_config_channel(g_adc, kBatteryChannel, &channel);

  adc_cali_curve_fitting_config_t cali = {};
  cali.unit_id = ADC_UNIT_1;
  cali.chan = kBatteryChannel;
  cali.atten = ADC_ATTEN_DB_12;
  cali.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_curve_fitting(&cali, &g_adc_cali) != ESP_OK) {
    ESP_LOGW(TAG, "ADC senza taratura: la misura della batteria è approssimata");
    g_adc_cali = nullptr;
  }
}

int battery::read_mv() {
  if (!g_adc) return -1;
  int sum = 0, count = 0;
  for (int i = 0; i < 8; ++i) {
    int value = 0;
    esp_err_t err;
    if (g_adc_cali) {
      err = adc_oneshot_get_calibrated_result(g_adc, g_adc_cali, kBatteryChannel, &value);
    } else {
      err = adc_oneshot_read(g_adc, kBatteryChannel, &value);
      value = value * 3100 / 4095;  // stima senza taratura
    }
    if (err == ESP_OK) {
      sum += value;
      ++count;
    }
  }
  return count ? sum / count * kBatteryDivider : -1;
}

// ------------------------------------------------------------------ microfono

bool mic::start(bool left_slot) {
  if (g_mic) return true;
  i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  // Mezzo secondo di margine se chi legge resta indietro.
  channel.dma_desc_num = 16;
  channel.dma_frame_num = 512;
  if (i2s_new_channel(&channel, nullptr, &g_mic) != ESP_OK) {
    g_mic = nullptr;
    return false;
  }
  i2s_pdm_rx_config_t cfg = {};
  cfg.clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(kSampleRate);
  // Sovracampionamento 128: clock PDM a 2,048 MHz, nel campo normale dell'SPM1423 (1-3,25 MHz).
  cfg.clk_cfg.dn_sample_mode = I2S_PDM_DSR_16S;
  cfg.slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  // Il microfono trasmette su un solo fronte del clock, deciso da come è saldato il suo piedino
  // SEL. M5Unified legge quello "destro"; se il livello resta a zero va provato l'altro
  // (impostazione "microfono_sinistro").
  cfg.slot_cfg.slot_mask = left_slot ? I2S_PDM_SLOT_LEFT : I2S_PDM_SLOT_RIGHT;
  cfg.gpio_cfg.clk = pin::kMicClock;
  cfg.gpio_cfg.din = pin::kMicData;
  if (i2s_channel_init_pdm_rx_mode(g_mic, &cfg) != ESP_OK || i2s_channel_enable(g_mic) != ESP_OK) {
    ESP_LOGE(TAG, "microfono non avviato");
    i2s_del_channel(g_mic);
    g_mic = nullptr;
    return false;
  }
  return true;
}

void mic::stop() {
  if (!g_mic) return;
  i2s_channel_disable(g_mic);
  i2s_del_channel(g_mic);
  g_mic = nullptr;
}

bool mic::running() { return g_mic != nullptr; }

size_t mic::read(int16_t* samples, size_t max_samples, uint32_t timeout_ms) {
  if (!g_mic) return 0;
  size_t bytes = 0;
  const esp_err_t err = i2s_channel_read(g_mic, samples, max_samples * sizeof(int16_t), &bytes, timeout_ms);
  if (err != ESP_OK && err != ESP_ERR_TIMEOUT) return 0;
  return bytes / sizeof(int16_t);
}

// ------------------------------------------------------------------ microSD

bool storage::mount() {
  if (g_card || g_internal != WL_INVALID_HANDLE) return true;
  return mount_sd() || mount_internal();
}

void storage::unmount() {
  if (g_card) {
    esp_vfs_fat_sdcard_unmount(kMountPoint, g_card);
    g_card = nullptr;
  } else if (g_internal != WL_INVALID_HANDLE) {
    esp_vfs_fat_spiflash_unmount_rw_wl(kMountPoint, g_internal);
    g_internal = WL_INVALID_HANDLE;
  }
}

bool storage::mounted() { return g_card != nullptr || g_internal != WL_INVALID_HANDLE; }

bool storage::internal() { return g_card == nullptr && g_internal != WL_INVALID_HANDLE; }

bool storage::info(uint64_t& total, uint64_t& free_bytes) {
  if (!storage::mounted()) return false;
  return esp_vfs_fat_info(kMountPoint, &total, &free_bytes) == ESP_OK;
}

}  // namespace qk::board
