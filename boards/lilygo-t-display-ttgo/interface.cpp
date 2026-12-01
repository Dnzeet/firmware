#include "core/powerSave.h"
#include "core/utils.h"
#include "hal/bright/bright.h"

#include <Button.h>
#include <globals.h>
#include <interface.h>

#define ADC_EN 14
#define BTN_ACT LOW
#define UP_BTN 35
#define DW_BTN 0

// ======================================================
// ===================== BUTTON FLAGS ===================
// ======================================================

volatile bool nxtPress = false;
volatile bool prvPress = false;
volatile bool ecPress = false;
volatile bool slPress = false;
volatile bool holdNext = false;
volatile bool holdPrev = false;

// ======================================================
// ===================== CALLBACK BTN1 ==================
// ======================================================

static void onButtonSingleClickCb1(void *button_handle, void *usr_data) { slPress = true; }

static void onButtonHoldCb1(void *button_handle, void *usr_data) { holdNext = true; }

static void onButtonDoubleClickCb1(void *button_handle, void *usr_data) { return; }

// ======================================================
// ===================== CALLBACK BTN2 ==================
// ======================================================

static void onButtonSingleClickCb2(void *button_handle, void *usr_data) { ecPress = true; }

static void onButtonHoldCb2(void *button_handle, void *usr_data) { holdPrev = true; }

static void onButtonDoubleClickCb2(void *button_handle, void *usr_data) { powerOff(); }

// ======================================================
// ===================== BUTTON OBJECT ==================
// ======================================================

Button *btn1 = nullptr;
Button *btn2 = nullptr;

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
    // CC1101/NRF24/W5500 share the main SPI bus (sck=25, miso=27, mosi=26)
    bruceConfigPins.CC1101_bus = {
        (gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)38, (gpio_num_t)37, GPIO_NUM_NC
    }; // sck,miso,mosi,cs,gdo0,gdo2
    bruceConfigPins.NRF24_bus = {
        (gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)32, (gpio_num_t)39
    }; // sck,miso,mosi,cs(ss),ce
#if !defined(LITE_VERSION)
    bruceConfigPins.W5500_bus = {
        (gpio_num_t)25, (gpio_num_t)27, (gpio_num_t)26, (gpio_num_t)38, (gpio_num_t)37, GPIO_NUM_NC
    }; // sck,miso,mosi,cs,int,rst
#endif

    // setup buttons (1.16.1 ESP32_Button logic)
    pinMode(DW_BTN, INPUT_PULLUP);
    pinMode(UP_BTN, INPUT_PULLUP);

    if (btn1 == nullptr) {
        button_config_t bt1 = {
            .type = BUTTON_TYPE_GPIO,
            .long_press_time = 200,
            .short_press_time = 120,
            .gpio_button_config = {.gpio_num = DW_BTN, .active_level = 0},
        };

        btn1 = new Button(bt1);
        btn1->attachSingleClickEventCb(&onButtonSingleClickCb1, NULL);
        btn1->attachLongPressStartEventCb(&onButtonHoldCb1, NULL);
        btn1->attachDoubleClickEventCb(&onButtonDoubleClickCb1, NULL);
    }

    if (btn2 == nullptr) {
        button_config_t bt2 = {
            .type = BUTTON_TYPE_GPIO,
            .long_press_time = 200,
            .short_press_time = 120,
            .gpio_button_config = {.gpio_num = UP_BTN, .active_level = 0},
        };

        btn2 = new Button(bt2);
        btn2->attachSingleClickEventCb(&onButtonSingleClickCb2, NULL);
        btn2->attachLongPressStartEventCb(&onButtonHoldCb2, NULL);
        btn2->attachDoubleClickEventCb(&onButtonDoubleClickCb2, NULL);
    }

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
void _setBrightness(uint8_t brightval) {
    if (brightval == 0) {
        ledcWrite(TFT_BL, 0);
        return;
    }
    hal_bright_set(TFT_BL, brightval);
}

/*********************************************************************
** Function: InputHandler
** Handles the variables PrevPress, NextPress, SelPress, AnyKeyPress and EscPress
**********************************************************************/
void InputHandler(void) {
    static unsigned long tm = 0;
    static bool btn_pressed = false;
    static unsigned long holdTimer = 0;

    // ================= AUTO SCROLL HOLD =================
    if (holdNext || holdPrev) {
        if (millis() - holdTimer > 300) {
            holdTimer = millis();

            if (holdNext) nxtPress = true;
            if (holdPrev) prvPress = true;
        }

        if (digitalRead(DW_BTN) == HIGH) holdNext = false;
        if (digitalRead(UP_BTN) == HIGH) holdPrev = false;
    }

    // ================= MAIN INPUT LOGIC =================
    if (nxtPress || prvPress || ecPress || slPress) btn_pressed = true;

    if (millis() - tm > 200 || LongPress) {
        if (btn_pressed) {
            btn_pressed = false;
            tm = millis();

            if (wakeUpScreen()) {
                nxtPress = false;
                prvPress = false;
                ecPress = false;
                slPress = false;
                return;
            }

            AnyKeyPress = true;
            SelPress = slPress;
            EscPress = ecPress;
            NextPress = nxtPress;
            PrevPress = prvPress;

            nxtPress = false;
            prvPress = false;
            ecPress = false;
            slPress = false;
        }
    }
}

void checkWakeReason() {
    if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
        unsigned long pressStart = millis();

        while (digitalRead(UP_BTN) == BTN_ACT) { delay(10); }

        unsigned long pressDuration = millis() - pressStart;

        if (pressDuration < 500) { powerOff(); }
    }
}

void powerOff() {
    tft.fillScreen(bruceConfig.bgColor);
    digitalWrite(TFT_BL, LOW);
    tft.writecommand(0x10);
    digitalWrite(ADC_EN, LOW);
    esp_sleep_enable_ext0_wakeup((gpio_num_t)UP_BTN, BTN_ACT);
    esp_deep_sleep_start();
}
