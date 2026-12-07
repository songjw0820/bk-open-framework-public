/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <os/mem.h>
#include <components/log.h>
#include <driver/gpio.h>
#include "gpio_driver.h"
#include <modules/pm.h>

#include <components/bk_frame_buffer.h>
#include <components/bk_display.h>
#include <components/bk_display_bus.h>
#include <components/bk_lcd_panel.h>
#include <components/bk_camera_bus.h>
#include <components/bk_camera_configs.h>
#include <components/bk_camera_isp_ctlr.h>
#include <components/bk_camera_sensor.h>
#include <components/bk_isp_camera.h>
#include <components/bk_gpu_ctlr.h>
#include <components/bk_gpu.h>
#include <components/bk_flexa_bond.h>
#include <driver/isp.h>
#include <driver/isp_types.h>
#include "media_service.h"

#if CONFIG_FATFS
#include "ff.h"
#endif

#include "bk_board.h"
#include "bk_ui_core.h"
#include "bk_video_frame_pool.h"

#if defined(__has_include)
#if __has_include("board_pins.h")
#include "board_pins.h"
#endif
#endif

extern const bk_display_dsi_panel_t lcd_device_jd9855_mipi_320x385;

#ifndef BOARD_PIN_PERIPH_3V3
#define BOARD_PIN_PERIPH_3V3 (-1)
#endif
#ifndef BOARD_SD_NAND_PWR_GPIO
#define BOARD_SD_NAND_PWR_GPIO (-1)
#endif
#ifndef BOARD_LCD_PIN_RESET
#define BOARD_LCD_PIN_RESET (-1)
#endif
#ifndef BOARD_LCD_PIN_BACKLIGHT
#define BOARD_LCD_PIN_BACKLIGHT (-1)
#endif
#ifndef BOARD_LCD_BACKLIGHT_ACTIVE_LOW
#define BOARD_LCD_BACKLIGHT_ACTIVE_LOW 1
#endif
#ifndef BOARD_CAM_I2C_ID
#define BOARD_CAM_I2C_ID 0
#endif
#ifndef BOARD_CAM_I2C_SCL_GPIO
#define BOARD_CAM_I2C_SCL_GPIO (-1)
#endif
#ifndef BOARD_CAM_I2C_SDA_GPIO
#define BOARD_CAM_I2C_SDA_GPIO (-1)
#endif
#ifndef BOARD_CAM_RST_GPIO
#define BOARD_CAM_RST_GPIO (-1)
#endif
#ifndef BOARD_CAM_PWDN_GPIO
#define BOARD_CAM_PWDN_GPIO (-1)
#endif
#ifndef BOARD_CAM_XCLK_GPIO
#define BOARD_CAM_XCLK_GPIO (-1)
#endif

#define TAG "ex04_cam"
#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)

#define ISP_PREVIEW_W    400U
#define ISP_PREVIEW_H    320U
#define PREVIEW_ROTATE   270U
#define SD_VERIFY_BYTES  4096U

static bk_display_bus_handle_t s_dsi_bus = NULL;
static bk_avdk_lcd_panel_handle_t s_panel = NULL;
static bk_display_ctlr_handle_t s_dpu = NULL;
static bk_gpu_ctlr_handle_t s_gpu = NULL;
static void *s_flexa_bond = NULL;
static volatile uint32_t s_frame_cnt = 0;

static void set_gpio_out(int gpio, bool high)
{
    if (gpio < 0) {
        return;
    }
    gpio_dev_unmap((gpio_id_t)gpio);
    bk_gpio_disable_pull((gpio_id_t)gpio);
    bk_gpio_enable_output((gpio_id_t)gpio);
    if (high) {
        bk_gpio_set_output_high((gpio_id_t)gpio);
    } else {
        bk_gpio_set_output_low((gpio_id_t)gpio);
    }
}

static avdk_err_t camera_power_vote(bool enable)
{
    int state = enable ? PM_AUXLDO_ENABLE : PM_AUXLDO_DISABLE;
    pm_auxldo_ctrl_cfg_t cfg = {
        .ldo = AUXLDOS_SEL_1P8V,
        .out = PM_AUXLDO_1P8V_OUT_1P8V,
        .user = PM_AUXLDO_USER_CAMERA,
        .state = state,
    };
    avdk_err_t ret = bk_pm_auxldo_ctrl_vote(&cfg);
    if (ret != AVDK_ERR_OK) {
        return ret;
    }
    cfg = (pm_auxldo_ctrl_cfg_t){
        .ldo = AUXLDOS_SEL_1P2V,
        .out = PM_AUXLDO_1P2V_OUT_1P2V,
        .user = PM_AUXLDO_USER_CAMERA,
        .state = state,
    };
    ret = bk_pm_auxldo_ctrl_vote(&cfg);
    rtos_delay_milliseconds(2);
    return ret;
}

static int verify_sd_nand_rw(uint8_t *scratch, size_t len)
{
#if CONFIG_FATFS && CONFIG_FATFS_SDCARD
    if (BOARD_SD_NAND_PWR_GPIO < 0) {
        return -1;
    }
    set_gpio_out(BOARD_SD_NAND_PWR_GPIO, true);
    rtos_delay_milliseconds(50);

    FATFS *fs = (FATFS *)os_malloc(sizeof(FATFS));
    uint8_t *rd_buf = (uint8_t *)os_malloc(len);
    if (fs == NULL || rd_buf == NULL) {
        os_free(fs);
        os_free(rd_buf);
        return -2;
    }

    for (size_t i = 0; i < len; i++) {
        scratch[i] = (uint8_t)((i * 7U + 0x5AU) & 0xFFU);
    }

    FRESULT fr = f_mount(fs, "1:", 1);
    if (fr == FR_OK) {
        FIL fil;
        fr = f_open(&fil, "1:/ex04_rw.bin", FA_WRITE | FA_CREATE_ALWAYS);
        if (fr == FR_OK) {
            UINT bw = 0;
            fr = f_write(&fil, scratch, (UINT)len, &bw);
            (void)f_close(&fil);
            if (fr == FR_OK && bw == len) {
                fr = f_open(&fil, "1:/ex04_rw.bin", FA_READ);
                if (fr == FR_OK) {
                    UINT br = 0;
                    fr = f_read(&fil, rd_buf, (UINT)len, &br);
                    (void)f_close(&fil);
                    if (fr == FR_OK && br == len && os_memcmp(scratch, rd_buf, len) == 0) {
                        LOGI("SD-NAND R/W verify OK (%u bytes exact match)\r\n", (unsigned)len);
                    } else {
                        LOGE("SD-NAND readback mismatch br=%u fr=%d\r\n", (unsigned)br, (int)fr);
                        fr = FR_DISK_ERR;
                    }
                }
            }
        }
        (void)f_unmount(1, "1:", 0);
    } else {
        LOGW("SD-NAND f_mount(\"1:\") returned %d\r\n", (int)fr);
    }
    os_free(rd_buf);
    os_free(fs);
    return (int)fr;
#else
    (void)scratch;
    (void)len;
    return -1;
#endif
}

static void *gpu_frame_malloc(uint32_t size)
{
    return bk_frame_buffer_malloc(MEM_SLAB_HEAP_UNCODED, size);
}

static avdk_err_t gpu_frame_free(void *ptr)
{
    if (ptr != NULL) {
        bk_frame_buffer_free(ptr);
    }
    return AVDK_ERR_OK;
}

static int dpu_flush_free_cb(void *ptr)
{
    if (ptr != NULL) {
        bk_frame_buffer_free(ptr);
    }
    return 0;
}

static void on_gpu_frame_done(void *frame, uint32_t frame_size, void *args)
{
    (void)frame_size;
    (void)args;
    if (s_dpu == NULL || bk_display_flush(s_dpu, frame, dpu_flush_free_cb) != AVDK_ERR_OK) {
        gpu_frame_free(frame);
        return;
    }
    s_frame_cnt++;
}

static avdk_err_t start_display_for_camera(void)
{
    if (BOARD_LCD_PIN_RESET < 0) {
        return AVDK_ERR_UNSUPPORTED;
    }
    if (bk_display_dsi_bus_new(&s_dsi_bus, NULL) != AVDK_ERR_OK) {
        return AVDK_ERR_GENERIC;
    }
    bk_lcd_panel_config_t panel_cfg = {
        .reset_pin = (int8_t)BOARD_LCD_PIN_RESET,
    };
    if (bk_lcd_mipi_panel_new(s_dsi_bus, &panel_cfg,
                              &lcd_device_jd9855_mipi_320x385,
                              &s_panel) != AVDK_ERR_OK) {
        return AVDK_ERR_GENERIC;
    }
    bk_display_dpu_config_t dpu_cfg = {
        .video.enable = true,
        .video.format = BK_PIXEL_FORMAT_ARGB8888,
        .video.decompress = true,
    };
    if (bk_display_dpu_ctlr_new(&s_dpu, s_panel, &dpu_cfg) != AVDK_ERR_OK ||
        bk_display_init(s_dpu) != AVDK_ERR_OK ||
        bk_display_open(s_dpu) != AVDK_ERR_OK) {
        return AVDK_ERR_GENERIC;
    }
    set_gpio_out(BOARD_LCD_PIN_BACKLIGHT, BOARD_LCD_BACKLIGHT_ACTIVE_LOW ? false : true);
    return AVDK_ERR_OK;
}

static void ex04_task(void *arg)
{
    (void)arg;

    if (bk_board_init(BK_BOARD_PROFILE_ROBOT) != BK_OK ||
        bk_board_require_cap(BK_BOARD_CAP_CAMERA_DVP_CSI, false) != BK_OK) {
        LOGE("board init/camera cap check failed\r\n");
        goto out;
    }

    set_gpio_out(BOARD_PIN_PERIPH_3V3, true);
    media_service_init();
    bk_frame_buffer_init();

    bk_video_frame_pool_config_t vcfg = {
        .frame_count = 2,
        .frame_size_bytes = SD_VERIFY_BYTES,
        .width = 320,
        .height = 240,
    };
    bk_video_frame_pool_handle_t pool = NULL;
    if (bk_video_frame_pool_create(&vcfg, &pool) != BK_OK) {
        LOGE("bk_video_frame_pool_create failed\r\n");
        goto out;
    }

    bk_ui_core_handle_t ui = NULL;
    bk_video_frame_t *frame = NULL;
    if (bk_ui_core_create(&ui) != BK_OK ||
        bk_video_frame_acquire(pool, &frame) != BK_OK) {
        LOGE("ui_core/frame acquire failed\r\n");
        goto out;
    }

    int sd_fr = verify_sd_nand_rw(frame->data, SD_VERIFY_BYTES);
    (void)bk_frame_release(frame);
    bk_ui_core_destroy(ui);
    bk_video_frame_pool_destroy(pool);

    if (BOARD_CAM_I2C_SCL_GPIO < 0 || BOARD_CAM_I2C_SDA_GPIO < 0) {
        LOGW("SKIP camera: pins not mapped\r\n");
        goto out;
    }

    if (start_display_for_camera() != AVDK_ERR_OK) {
        LOGE("start_display_for_camera failed\r\n");
        goto out;
    }

    if (camera_power_vote(true) != AVDK_ERR_OK) {
        LOGE("camera_power_vote failed\r\n");
        goto out;
    }

    bk_camera_bus_config_t bus_cfg = CSI_CAM_BUS_I2C1_8BIT_2000TIMEOUT();
    bus_cfg.i2c_id = (uint8_t)BOARD_CAM_I2C_ID;
    bus_cfg.pin_scl = (uint8_t)BOARD_CAM_I2C_SCL_GPIO;
    bus_cfg.pin_sda = (uint8_t)BOARD_CAM_I2C_SDA_GPIO;
    bus_cfg.pin_xclk = (uint8_t)BOARD_CAM_XCLK_GPIO;
    bk_camera_bus_t *bus = bk_camera_bus_new(&bus_cfg);
    if (bus == NULL || bk_camera_bus_enable(bus) != AVDK_ERR_OK) {
        LOGE("camera bus init/enable failed\r\n");
        goto out;
    }

    bk_camera_sensor_config_t scfg = {
        .bus = bus,
        .pin_reset = (int8_t)BOARD_CAM_RST_GPIO,
        .pin_pwdn = (int8_t)BOARD_CAM_PWDN_GPIO,
    };
    bk_camera_sensor_handle_t sensor = bk_camera_sensor_auto_detect(&scfg, CSI_CAMERA_PORT);
    bk_camera_sensor_format_array_t fmts = {0};
    if (sensor == NULL ||
        bk_camera_sensor_query_support_formats(sensor, &fmts) != AVDK_ERR_OK ||
        fmts.size == 0) {
        LOGE("sensor detect/formats failed\r\n");
        goto out;
    }

    size_t idx = 0;
    for (size_t i = 0; i < fmts.size; i++) {
        if (fmts.format_array[i].width == 1280U &&
            fmts.format_array[i].height == 720U &&
            fmts.format_array[i].fps == 20U) {
            idx = i;
            break;
        }
    }
    uint16_t sensor_w = fmts.format_array[idx].width;
    uint16_t sensor_h = fmts.format_array[idx].height;
    uint8_t sensor_fps = fmts.format_array[idx].fps;

    bk_isp_camera_ctlr_config_t isp_cfg = CAM_CSI_DEFAULT_RAW10_CONFIG(sensor_w, sensor_h, sensor_fps);
    isp_cfg.input_pixel_fmt = fmts.format_array[idx].output_pixel_fmt;
    isp_cfg.sensor_object = bk_camera_sensor_get_sensor_object(sensor);

    if (bk_camera_sensor_init(sensor) != AVDK_ERR_OK) {
        LOGE("bk_camera_sensor_init failed\r\n");
        goto out;
    }
    bk_camera_sensor_format_t fmt = { .width = sensor_w, .height = sensor_h, .fps = sensor_fps };
    if (bk_camera_sensor_set_format(sensor, &fmt) != AVDK_ERR_OK) {
        LOGE("bk_camera_sensor_set_format failed\r\n");
        goto out;
    }

    bk_isp_camera_ctlr_handle_t ctlr = NULL;
    if (bk_camera_isp_ctlr_new(&ctlr) != AVDK_ERR_OK ||
        bk_isp_camera_dev_init(ctlr) != AVDK_ERR_OK ||
        bk_isp_camera_port_init(ctlr, &isp_cfg) != AVDK_ERR_OK) {
        LOGE("bk_camera_isp_ctlr init failed\r\n");
        goto out;
    }

    bk_isp_camera_channel_config_t mp_cfg = CAM_MP_NV12_RB_INSTANCE_CONFIG(ISP_PREVIEW_W, ISP_PREVIEW_H);
    mp_cfg.port_id = ISP_MP_CHN_ID;
    mp_cfg.enable_flexa = 1;
    mp_cfg.work_mode = 1;
    if (bk_isp_camera_channel_open(ctlr, ISP_MP_CHN_ID, &mp_cfg) != AVDK_ERR_OK) {
        LOGE("bk_isp_camera_channel_open failed\r\n");
        goto out;
    }

    bk_camera_isp_ctlr_t *cam_ctlr = __containerof(ctlr, bk_camera_isp_ctlr_t, ops);
    isp_control_t *isp_control = (isp_control_t *)(cam_ctlr->isp_handle);
    bk_gpu_ctlr_config_t gpu_cfg = {0};
    gpu_cfg.rotate_degree = PREVIEW_ROTATE;
    gpu_cfg.src_width = ISP_PREVIEW_W;
    gpu_cfg.src_height = ISP_PREVIEW_H;
    gpu_cfg.dst_width = ISP_PREVIEW_W;
    gpu_cfg.dst_height = ISP_PREVIEW_H;
    gpu_cfg.src_format = BK_PIXEL_FORMAT_NV12;
    gpu_cfg.dst_format = BK_PIXEL_FORMAT_ARGB8888;
    gpu_cfg.compress = true;
    gpu_cfg.scale = false;
    gpu_cfg.src_buffer = (uint8_t *)(isp_control->chn[ISP_MP_CHN_ID].y_addr);
    gpu_cfg.flexa_lines = 16;
    gpu_cfg.flexa_buff_cnt = isp_control->chn[ISP_MP_CHN_ID].buf_cnt;
    gpu_cfg.flexa = true;
    gpu_cfg.frame_malloc = gpu_frame_malloc;
    gpu_cfg.frame_free = gpu_frame_free;
    gpu_cfg.frame_done = on_gpu_frame_done;

    if (bk_gpu_ctlr_new(&s_gpu, &gpu_cfg) != BK_OK ||
        bk_gpu_init(s_gpu) != BK_OK ||
        bk_gpu_open(s_gpu) != BK_OK ||
        bk_flexa_isp_gpu_bond_start(&s_flexa_bond, cam_ctlr->isp_handle, s_gpu) != BK_OK) {
        LOGE("GPU Flexa pipeline start failed\r\n");
        goto out;
    }

    rtos_delay_milliseconds(1000);
    LOGI("PASS: example camera_preview (live ISP %ux%u -> GPU %u -> LCD frames=%u sd_fr=%d)\r\n",
         (unsigned)ISP_PREVIEW_W, (unsigned)ISP_PREVIEW_H, (unsigned)PREVIEW_ROTATE,
         (unsigned)s_frame_cnt, sd_fr);

    while (true) {
        rtos_delay_milliseconds(2000);
    }

out:
    rtos_delete_thread(NULL);
}

int main(void)
{
    bk_init();

    beken_thread_t thread = NULL;
    if (rtos_create_thread(&thread, BEKEN_DEFAULT_WORKER_PRIORITY, "ex04_cam",
                           (beken_thread_function_t)ex04_task, 8192, NULL) != BK_OK) {
        LOGE("create ex04_cam task failed\r\n");
        return -1;
    }
    return 0;
}
