#pragma once

#include <LovyanGFX.hpp>

#ifndef FIELD_TFT_DRIVER
#define FIELD_TFT_DRIVER 1 // Default: GC9A01; 2=ILI9341; 3=ILI9488
#endif

#if FIELD_TFT_DRIVER < 1 || FIELD_TFT_DRIVER > 3
#error "FIELD_TFT_DRIVER must be 1 (GC9A01), 2 (ILI9341), or 3 (ILI9488)"
#endif

// Explicit SPI wiring for one selected panel per firmware build.
// No run-time auto-detection is attempted: the modules may not expose usable MISO/ID pins.
class FieldAtlasDisplay : public lgfx::LGFX_Device {
 private:
  lgfx::Bus_SPI bus_;
#if FIELD_TFT_DRIVER == 1
  lgfx::Panel_GC9A01 panel_;
#elif FIELD_TFT_DRIVER == 2
  lgfx::Panel_ILI9341 panel_;
#else
  lgfx::Panel_ILI9488 panel_;
#endif

 public:
  FieldAtlasDisplay(int16_t sclk, int16_t mosi, int16_t cs, int16_t dc, int16_t rst) {
    auto busConfig = bus_.config();
    busConfig.spi_mode = 0;
    busConfig.freq_write = 8000000;
    busConfig.freq_read = 4000000;
    busConfig.pin_sclk = sclk;
    busConfig.pin_mosi = mosi;
    busConfig.pin_miso = -1; // Display write-only; RM3100 reads use the separate Arduino SPI object.
    busConfig.pin_dc = dc;
    busConfig.spi_3wire = true;
    busConfig.use_lock = true;
    bus_.config(busConfig);

    panel_.setBus(&bus_);
    auto panelConfig = panel_.config();
    panelConfig.pin_cs = cs;
    panelConfig.pin_rst = rst;
    panelConfig.pin_busy = -1;
    panel_.config(panelConfig);
    setPanel(&panel_);
  }
};
