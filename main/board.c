#include "board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_jd9853.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lvgl_port.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_wifi.h"

// Pins from Waveshare's ESP-IDF demo (the Arduino pins on their wiki page are for another board).
#define PIN_SCLK 1
#define PIN_MOSI 2
#define PIN_MISO 3
#define PIN_LCD_CS 14
#define PIN_LCD_DC 15
#define PIN_LCD_RST 22
#define PIN_LCD_BL 23
#define PIN_I2C_SDA 18
#define PIN_I2C_SCL 19
#define PIN_TOUCH_RST 20
#define PIN_BUTTON 9

#define LCD_W 172
#define LCD_H 320
#define LCD_X_GAP 34 // the 172 columns sit in the middle of the controller's 240
#define SCREEN_SETTLE_MS 120 // between going to sleep and waking
#define TOUCH_ADDR 0x63
#define TOUCH_MISSES 3 // reads in a row without a finger before it counts as lifted (45 ms)
#define IMU_ADDR 0x6B // QMI8658
// The chip sits on the back of the board with its y axis pointing down (checked on the board).
#define ACCEL_RIGHT(raw) (raw[0])
#define ACCEL_UP(raw) (-raw[1])
#define MOTION_MG 80
#define MOTION_READS 2 // in a row

static const char *TAG = "board";
static i2c_master_dev_handle_t touch, imu;
static bool imu_ok, moved;
static esp_lcd_panel_io_handle_t panel_io;
static esp_lcd_panel_handle_t panel;
static lv_display_t *display;
static lv_timer_t *screen_timer;
static bool asleep;
static int light;
static uint32_t changed_at;
static esp_pm_lock_handle_t full_speed;

static void backlight_init(void)
{
    gpio_hold_dis(PIN_LCD_BL);
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz = 5000,
        .clk_cfg = LEDC_USE_XTAL_CLK, // stays the same when the processor slows down
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    const ledc_channel_config_t channel = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .gpio_num = PIN_LCD_BL,
        .duty = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

static void set_backlight(int percent)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, percent * 1023 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

// The backlight waits until the screen has woken, so nothing unfinished is seen.
static void update_screen(lv_timer_t *t)
{
    if (lv_tick_elaps(changed_at) < SCREEN_SETTLE_MS) return;
    if (asleep != !light) {
        set_backlight(0);
        asleep = !light;
        esp_lcd_panel_io_tx_param(panel_io, asleep ? LCD_CMD_SLPIN : LCD_CMD_SLPOUT, NULL, 0);
        changed_at = lv_tick_get();
        return;
    }
    set_backlight(light);
    lv_timer_pause(screen_timer);
}

void board_backlight(int percent)
{
    light = percent;
    if (!light) set_backlight(0);
    lv_timer_resume(screen_timer);
    update_screen(NULL);
}

void board_rest(bool rest)
{
    static bool resting;
    if (rest == resting) return;
    resting = rest;
    if (rest) esp_pm_lock_release(full_speed);
    else esp_pm_lock_acquire(full_speed);
}

static void speed_init(void)
{
    ESP_ERROR_CHECK(esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "in use", &full_speed));
    ESP_ERROR_CHECK(esp_pm_lock_acquire(full_speed));
    const esp_pm_config_t cfg = {.max_freq_mhz = 160, .min_freq_mhz = 40};
    ESP_ERROR_CHECK(esp_pm_configure(&cfg));
}

bool board_button_pressed(void)
{
    return gpio_get_level(PIN_BUTTON) == 0;
}

static void display_init(void)
{
    const spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_W * LCD_H * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = JD9853_PANEL_IO_SPI_CONFIG(PIN_LCD_CS, PIN_LCD_DC, NULL, NULL);
    io_cfg.pclk_hz = 80 * 1000 * 1000;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &panel_io));

    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_jd9853(panel_io, &panel_cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel, LCD_X_GAP, 0));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    const lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = panel_io,
        .panel_handle = panel,
        .buffer_size = LCD_H * 60, // smaller makes the large letters of the screensaver slow
        .double_buffer = true,
        .hres = LCD_W,
        .vres = LCD_H,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {.buff_dma = true, .swap_bytes = true},
    };
    display = lvgl_port_add_disp(&disp_cfg);
    lvgl_port_lock(0);
    screen_timer = lv_timer_create(update_screen, 10, NULL);
    lv_timer_pause(screen_timer);
    lvgl_port_unlock();
}

// AXS5106L: from register 1, [1] = finger count, [2..3] = x, [4..5] = y. x runs right to left.
static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    static lv_point_t last;
    static int missed = TOUCH_MISSES;
    const uint8_t reg = 0x01;
    uint8_t raw[8] = {0};

    if (missed < TOUCH_MISSES) missed++;
    if (i2c_master_transmit(touch, &reg, 1, 20) == ESP_OK &&
        i2c_master_receive(touch, raw, sizeof raw, 20) == ESP_OK) {
        int fingers = raw[1] & 0x0F;
        if (fingers == 1 || fingers == 2) {
            int x = ((raw[2] & 0x0F) << 8) | raw[3];
            int y = ((raw[4] & 0x0F) << 8) | raw[5];
            last.x = LV_CLAMP(0, LCD_W - 1 - x, LCD_W - 1);
            last.y = LV_CLAMP(0, y, LCD_H - 1);
            missed = 0;
        }
    }
    data->point = last;
    data->state = missed < TOUCH_MISSES ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool imu_write(uint8_t reg, uint8_t value)
{
    return i2c_master_transmit(imu, (uint8_t[]){reg, value}, 2, 20) == ESP_OK;
}

static void imu_init(i2c_master_bus_handle_t bus)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = IMU_ADDR, .scl_speed_hz = 400000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &cfg, &imu));
    uint8_t reg = 0x00, id = 0;
    i2c_master_transmit_receive(imu, &reg, 1, &id, 1, 50);
    if (id == 0x05) {
        imu_write(0x02, 0x40); // its clock on, as board_off stops it and then a reset does nothing
        vTaskDelay(pdMS_TO_TICKS(10));
        imu_write(0x60, 0xB0); // reset
        vTaskDelay(pdMS_TO_TICKS(20));
        imu_ok = imu_write(0x02, 0x40)     // low byte first, address counts up
                 && imu_write(0x03, 0x07)  // accelerometer 2 g, 62.5 Hz
                 && imu_write(0x08, 0x01); // accelerometer only
    }
    ESP_LOGI(TAG, "accelerometer %s", imu_ok ? "ready" : "not found, staying in portrait");
}

// Compares each reading with a slowly following average. Lifting or tilting differs from it for a
// while; a knock on the table is over within one reading.
static void check_motion(const int16_t raw[3])
{
    static int average[3], seen = -1;
    bool differs = false;
    for (int i = 0; i < 3; i++) {
        if (seen < 0) average[i] = raw[i];
        differs |= LV_ABS(raw[i] - average[i]) > MOTION_MG * 16384 / 1000;
        average[i] += (raw[i] - average[i]) / 8;
    }
    seen = differs ? LV_MAX(seen, 0) + 1 : 0;
    moved = seen >= MOTION_READS;
}

bool board_moved(void)
{
    return moved;
}

int board_read_turns(void)
{
    const uint8_t reg = 0x35;
    int16_t raw[3];
    if (!imu_ok || i2c_master_transmit_receive(imu, &reg, 1, (uint8_t *)raw, 6, 20) != ESP_OK) return -1;
    check_motion(raw);

    // At rest the reading points up. ACCEL_* translate the chip's axes to the screen's.
    int right = ACCEL_RIGHT(raw), up = ACCEL_UP(raw);
    int a = LV_ABS(right), b = LV_ABS(up);
    const int half_g = 16384 / 2;
    int turns = -1;
    if (b > half_g && b > a + a / 2) turns = up > 0 ? 0 : 2;
    else if (a > half_g && a > b + b / 2) turns = right > 0 ? 3 : 1;

    static int logged = -2;
    if (turns != logged) {
        logged = turns;
        ESP_LOGI(TAG, "accel mg x=%d y=%d z=%d -> turns %d", raw[0] * 1000 / 16384, raw[1] * 1000 / 16384,
                 raw[2] * 1000 / 16384, turns);
    }
    return turns;
}

// LVGL calls a remote turned clockwise "rotation 90": its left edge becomes the top.
void board_set_turns(int turns)
{
    bool sideways = turns & 1;
    esp_lcd_panel_set_gap(panel, sideways ? 0 : LCD_X_GAP, sideways ? LCD_X_GAP : 0);
    lv_display_set_rotation(display, (lv_display_rotation_t)turns); // also turns panel and touch
}

void board_off(void)
{
    vTaskPrioritySet(NULL, configMAX_PRIORITIES - 3); // nobody is to react to what stops now
    set_backlight(0);
    if (!asleep) {
        vTaskDelay(pdMS_TO_TICKS(SCREEN_SETTLE_MS)); // it may just have woken
        esp_lcd_panel_io_tx_param(panel_io, LCD_CMD_SLPIN, NULL, 0);
    }
    imu_write(0x08, 0x00); // accelerometer off
    imu_write(0x02, 0x41); // and its clock
    gpio_set_level(PIN_TOUCH_RST, 0);
    esp_wifi_stop();
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    gpio_hold_en(PIN_LCD_BL); // stays dark
    esp_deep_sleep_start();
}

static void touch_init(void)
{
    const gpio_config_t rst = {.mode = GPIO_MODE_OUTPUT, .pin_bit_mask = BIT64(PIN_TOUCH_RST)};
    ESP_ERROR_CHECK(gpio_config(&rst));
    gpio_set_level(PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    i2c_master_bus_handle_t bus;
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TOUCH_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &touch));

    imu_init(bus);

    lvgl_port_lock(0);
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read);
    lv_timer_set_period(lv_indev_get_read_timer(indev), 15); // the default 33 ms misses fast swipes
    lvgl_port_unlock();
}

void board_init(void)
{
    const gpio_config_t button = {
        .mode = GPIO_MODE_INPUT, .pull_up_en = true, .pin_bit_mask = BIT64(PIN_BUTTON)};
    ESP_ERROR_CHECK(gpio_config(&button));
    speed_init();
    backlight_init();
    display_init();
    touch_init();
}
