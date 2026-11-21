// ======================================================================================
//  LilyGo T-Display TTGO (ESP32, 16MB) -- interface.cpp
//
//  Logika 1.16.1 yang diadaptasi ke struktur 1.17:
//    * Tombol  : GPIO0  (DW_BTN) -> klik = Sel,  tahan = Next (auto-scroll)
//                GPIO35 (UP_BTN) -> klik = Esc,  tahan = Prev (auto-scroll),
//                                   dobel klik = power off
//    * Power   : ext0 wake di GPIO35 (LOW), bangun cukup dengan sekali tekan
//    * Pin RF  : CC1101 / NRF24 / W5500 persis seperti pins_arduino.h 1.16.1
//    * Rotasi  : 1 (sama dengan 1.16.1)
//
//  Yang dari 1.17 dipertahankan: bruceConfigPins.*, hal_bright (PWM backlight),
//  _post_setup_gpio().
//  Tombol TIDAK memakai hal_buttons_init_2() karena layout 2-tombol di HAL 1.17
//  (btn1 klik = Next, btn1 dobel/tahan = Sel, ...) berbeda dari pola 1.16.1.
// ======================================================================================

#include "core/powerSave.h"
#include "core/utils.h"
#include "hal/bright/bright.h"

#include <globals.h>
#include <interface.h>

// --------------------------------------------------------------------------------------
//  Pin
// --------------------------------------------------------------------------------------
#define ADC_EN 14 // enable pembacaan ADC baterai (ANALOG_BAT_PIN=34 ada di .ini)

#ifndef BTN_ACT
#define BTN_ACT LOW
#endif
#define DW_BTN 0  // GPIO0  : klik = Sel,  tahan = Next
#define UP_BTN 35 // GPIO35 : klik = Esc,  tahan = Prev, dobel klik = power off (+ pin bangun)

// Wiring modul RF sesuai pins_arduino.h 1.16.1 (BUKAN yang ada di connections.md 1.17).
// Kalau ingin kembali ke pembagian 1.17, tukar: CC1101 = 32/39 dan NRF24 = 38/37.
#define TTGO_CC1101_CS 38
#define TTGO_CC1101_GDO0 37
#define TTGO_NRF24_CS 32
#define TTGO_NRF24_CE 39
#define TTGO_W5500_CS 38
#define TTGO_W5500_INT 37

// --------------------------------------------------------------------------------------
//  Timing tombol
// --------------------------------------------------------------------------------------
#define BTN_DEBOUNCE_MS 20
#define BTN_HOLD_MS 200     // lewat ini = dianggap "tahan" (auto-scroll mulai)
#define BTN_REPEAT_MS 300   // jeda ulang auto-scroll saat ditahan
#define BTN_DBLCLICK_MS 450 // jarak antar-penekanan untuk dobel klik

struct TtgoBtn {
    uint8_t pin;
    bool raw;            // pembacaan mentah terakhir (true = ditekan)
    bool pressed;        // status stabil setelah debounce
    bool armed;          // false = tombol sedang ditekan saat boot (klik pembangun), diabaikan sampai dilepas
    bool holding;        // sudah melewati BTN_HOLD_MS
    bool swallowRelease; // pelepasan setelah penekanan dobel klik tidak dihitung sebagai klik
    bool clickPending;   // ada klik sebelumnya yang masih dalam jendela dobel klik
    uint32_t rawChangedAt;
    uint32_t pressedAt;
    uint32_t lastRepeatAt;
    uint32_t lastClickAt;
};

enum : uint8_t { BTN_EVT_CLICK = 1, BTN_EVT_HOLD = 2, BTN_EVT_DOUBLE = 4 };

static TtgoBtn btnDw = {DW_BTN};
static TtgoBtn btnUp = {UP_BTN};

static void initBtn(TtgoBtn &b) {
    pinMode(b.pin, INPUT_PULLUP);
    bool down = (digitalRead(b.pin) == BTN_ACT);
    b.raw = down;
    b.pressed = down;
    // Baca ulang status saat boot: kalau masih ditekan, itu klik yang membangunkan
    // dari deep sleep -> jangan dihitung.
    b.armed = !down;
    b.holding = false;
    b.swallowRelease = false;
    b.clickPending = false;
    b.rawChangedAt = millis();
}

// Non-blocking. Klik pertama langsung beraksi saat dilepas; dobel klik dikenali saat
// penekanan kedua (hanya jika doubleClick = true).
static uint8_t pollBtn(TtgoBtn &b, bool doubleClick) {
    uint8_t ev = 0;
    uint32_t now = millis();
    bool raw = (digitalRead(b.pin) == BTN_ACT);
    if (raw != b.raw) {
        b.raw = raw;
        b.rawChangedAt = now;
    }

    if (raw != b.pressed && now - b.rawChangedAt >= BTN_DEBOUNCE_MS) {
        b.pressed = raw;
        if (raw) { // ---- ditekan
            if (b.armed) {
                b.pressedAt = now;
                b.holding = false;
                if (doubleClick && b.clickPending && now - b.lastClickAt < BTN_DBLCLICK_MS) {
                    b.clickPending = false;
                    b.swallowRelease = true;
                    ev |= BTN_EVT_DOUBLE;
                }
            }
        } else { // ---- dilepas
            if (!b.armed) {
                b.armed = true; // klik pembangun selesai
            } else if (b.swallowRelease) {
                b.swallowRelease = false;
            } else if (!b.holding) {
                ev |= BTN_EVT_CLICK;
                b.clickPending = true;
                b.lastClickAt = now;
            }
            b.holding = false;
        }
    }

    if (b.pressed && b.armed && !b.swallowRelease) {
        if (!b.holding) {
            if (now - b.pressedAt >= BTN_HOLD_MS) {
                b.holding = true;
                b.lastRepeatAt = now;
                ev |= BTN_EVT_HOLD;
            }
        } else if (now - b.lastRepeatAt >= BTN_REPEAT_MS) {
            b.lastRepeatAt = now;
            ev |= BTN_EVT_HOLD;
        }
    }
    return ev;
}

/***************************************************************************************
** Function name: _setup_gpio()
** Description:   initial setup for the device
***************************************************************************************/
void _setup_gpio() {
    bruceConfigPins.i2c_bus = {(gpio_num_t)21, (gpio_num_t)22}; // sda, scl (Grove)
    bruceConfigPins.rfTx = 21;
    bruceConfigPins.rfRx = 22;
    bruceConfigPins.irTx = 2;
    bruceConfigPins.irRx = 15;
    bruceConfigPins.rotation = 1;
    bruceConfigPins.uart_bus = {(gpio_num_t)13, (gpio_num_t)12};   // rx, tx
    bruceConfigPins.gps_bus = {(gpio_num_t)13, (gpio_num_t)12};    // rx, tx
    bruceConfigPins.badusb_bus = {(gpio_num_t)13, (gpio_num_t)12}; // rx, tx
    bruceConfigPins.SDCARD_bus = {
        (gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)33
    }; // sck,miso,mosi,cs
    // Board's default/generic SPI bus (used by drivers without their own bus, e.g. RC522-SPI)
    bruceConfigPins.outer_bus = {(gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)33};
    bruceConfigPins.PN532_bus = {(gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)33};
    // CC1101/NRF24/W5500 berbagi bus SPI utama (sck=25, miso=27, mosi=26)
    bruceConfigPins.CC1101_bus = {
        (gpio_num_t)25,
        (gpio_num_t)27,
        (gpio_num_t)26,
        (gpio_num_t)TTGO_CC1101_CS,
        (gpio_num_t)TTGO_CC1101_GDO0,
        GPIO_NUM_NC
    }; // sck,miso,mosi,cs,gdo0,gdo2
    bruceConfigPins.NRF24_bus = {
        (gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)TTGO_NRF24_CS, (gpio_num_t)TTGO_NRF24_CE
    }; // sck,miso,mosi,cs(ss),ce
#if !defined(LITE_VERSION)
    bruceConfigPins.W5500_bus = {
        (gpio_num_t)25,
        (gpio_num_t)27,
        (gpio_num_t)26,
        (gpio_num_t)TTGO_W5500_CS,
        (gpio_num_t)TTGO_W5500_INT,
        GPIO_NUM_NC
    }; // sck,miso,mosi,cs,int,rst
#endif

    // setup buttons (logika 1.16.1, lihat header file)
    initBtn(btnDw);
    initBtn(btnUp);

    // setup POWER pin required by the vendor
    pinMode(ADC_EN, OUTPUT);
    digitalWrite(ADC_EN, HIGH);

    // Start with default IR, RF and RFID Configs, replace old
    bruceConfigPins.rfModule = CC1101_SPI_MODULE;
    bruceConfigPins.rfidModule = PN532_I2C_MODULE;

    Serial.begin(115200);
}

/***************************************************************************************
** Function name: _post_setup_gpio()
** Description:   second stage gpio setup after TFT is initialized
***************************************************************************************/
void _post_setup_gpio() {
    // Backlight control via PWM (must be after TFT init)
    hal_bright_attach(TFT_BL);
    hal_bright_set(TFT_BL, 100); // Full brightness initially
}

/*********************************************************************
**  Function: setBrightness
**  set brightness value
**********************************************************************/
void _setBrightness(uint8_t brightval) { hal_bright_set(TFT_BL, brightval); }

/*********************************************************************
** Function: InputHandler
** Handles the variables PrevPress, NextPress, SelPress, AnyKeyPress and EscPress
**  GPIO0  : klik = Sel,  tahan = Next
**  GPIO35 : klik = Esc,  tahan = Prev,  dobel klik = power off
**********************************************************************/
void InputHandler(void) {
    uint8_t dw = pollBtn(btnDw, false);
    uint8_t up = pollBtn(btnUp, true);

    if (up & BTN_EVT_DOUBLE) {
        powerOff(); // tidak kembali (deep sleep)
        return;
    }

    bool sel = dw & BTN_EVT_CLICK;
    bool nxt = dw & BTN_EVT_HOLD;
    bool esc = up & BTN_EVT_CLICK;
    bool prv = up & BTN_EVT_HOLD;
    if (!(sel || nxt || esc || prv)) return;

    // Tekanan pertama saat layar redup/mati hanya membangunkan layar
    if (wakeUpScreen()) return;

    AnyKeyPress = true;
    if (sel) SelPress = true;
    if (nxt) NextPress = true;
    if (esc) EscPress = true;
    if (prv) PrevPress = true;
}

/*********************************************************************
** Function: powerOff
** Dipanggil dobel klik GPIO35 (atau menu / auto sleep).
** Bangun dengan sekali tekan GPIO35 (ext0, level LOW).
**********************************************************************/
void powerOff() {
    // Tunggu tombol dilepas dulu, kalau tidak ext0 (LOW) langsung membangunkan lagi.
    uint32_t t0 = millis();
    while (digitalRead(UP_BTN) == BTN_ACT && millis() - t0 < 3000) delay(10);
    delay(80);

    tft.fillScreen(bruceConfig.bgColor);
    hal_bright_set(TFT_BL, 0); // backlight dipegang PWM, matikan lewat HAL juga
    digitalWrite(TFT_BL, LOW);
    tft.writecommand(0x28); // TFT_DISPOFF
    tft.writecommand(0x10); // TFT_SLPIN
    delay(120);

    digitalWrite(ADC_EN, LOW);
    esp_sleep_enable_ext0_wakeup((gpio_num_t)UP_BTN, BTN_ACT);
    esp_deep_sleep_start();
}
