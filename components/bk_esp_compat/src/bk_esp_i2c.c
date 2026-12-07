/* SPDX-License-Identifier: Apache-2.0 */
#include "bk_port_mem.h"
#include "bk_port_os.h"

#ifdef BEKEN_PLATFORM
#define i2c_config_t bk_armino_i2c_config_t
#include <driver/i2c.h>
#undef i2c_config_t
#endif

#include "i2c_bus.h"

#include <string.h>

#define BK_ESP_I2C_DEFAULT_TIMEOUT_MS 1000U
#define BK_ESP_I2C_DEFAULT_SPEED_HZ   100000U
#define BK_ESP_I2C_STACK_BUF_MAX      64U
#define BK_ESP_I2C_MAX_MOCKS          32U

struct bk_esp_i2c_master_bus {
    i2c_port_t port;
    uint32_t clk_speed_hz;
    bk_port_mutex_t lock;
    bool owns_hw;
};

struct bk_esp_i2c_master_dev {
    struct bk_esp_i2c_master_bus *bus;
    i2c_addr_bit_len_t addr_len;
    uint16_t dev_addr;
    uint32_t scl_speed_hz;
};

typedef struct {
    struct bk_esp_i2c_master_bus *master_bus;
    i2c_port_t port;
    uint32_t clk_speed_hz;
    uint8_t dev_count;
    uint32_t ref_count;
} bk_esp_i2c_bus_obj_t;

typedef struct {
    bk_esp_i2c_bus_obj_t *bus;
    i2c_master_dev_handle_t master_dev;
    uint8_t dev_addr;
    uint32_t clk_speed_hz;
} bk_esp_i2c_dev_obj_t;

static struct bk_esp_i2c_master_bus *s_master_buses[I2C_NUM_MAX];
static bk_esp_i2c_bus_obj_t *s_i2c_buses[I2C_NUM_MAX];

#ifndef BEKEN_PLATFORM
typedef struct {
    bool used;
    i2c_port_t port;
    uint16_t dev_addr;
    bk_esp_i2c_mock_xfer_cb_t cb;
    void *user_ctx;
} bk_esp_i2c_mock_entry_t;

static bk_esp_i2c_mock_entry_t s_mocks[BK_ESP_I2C_MAX_MOCKS];

static const bk_esp_i2c_mock_entry_t *find_mock(i2c_port_t port, uint16_t dev_addr)
{
    for (size_t i = 0; i < BK_ESP_I2C_MAX_MOCKS; ++i) {
        if (s_mocks[i].used && s_mocks[i].port == port && s_mocks[i].dev_addr == dev_addr) {
            return &s_mocks[i];
        }
    }
    return NULL;
}

esp_err_t bk_esp_i2c_register_mock(i2c_port_t port,
                                   uint16_t dev_addr,
                                   bk_esp_i2c_mock_xfer_cb_t cb,
                                   void *user_ctx)
{
    if (port < 0 || port >= I2C_NUM_MAX || cb == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    int free_idx = -1;
    for (int i = 0; i < (int)BK_ESP_I2C_MAX_MOCKS; ++i) {
        if (s_mocks[i].used) {
            if (s_mocks[i].port == port && s_mocks[i].dev_addr == dev_addr) {
                s_mocks[i].cb = cb;
                s_mocks[i].user_ctx = user_ctx;
                return ESP_OK;
            }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }

    if (free_idx < 0) {
        return ESP_ERR_NO_MEM;
    }

    s_mocks[free_idx].used = true;
    s_mocks[free_idx].port = port;
    s_mocks[free_idx].dev_addr = dev_addr;
    s_mocks[free_idx].cb = cb;
    s_mocks[free_idx].user_ctx = user_ctx;
    return ESP_OK;
}

void bk_esp_i2c_clear_mocks(void)
{
    memset(s_mocks, 0, sizeof(s_mocks));
}
#else
esp_err_t bk_esp_i2c_register_mock(i2c_port_t port,
                                   uint16_t dev_addr,
                                   bk_esp_i2c_mock_xfer_cb_t cb,
                                   void *user_ctx)
{
    (void)port;
    (void)dev_addr;
    (void)cb;
    (void)user_ctx;
    return ESP_ERR_NOT_SUPPORTED;
}

void bk_esp_i2c_clear_mocks(void)
{
}
#endif

static uint32_t normalize_timeout_ms(int xfer_timeout_ms)
{
    return (xfer_timeout_ms < 0) ? BK_ESP_I2C_DEFAULT_TIMEOUT_MS : (uint32_t)xfer_timeout_ms;
}

#ifdef BEKEN_PLATFORM
static bool map_port_to_bk_id(i2c_port_t port, i2c_id_t *out_id)
{
    if (port == I2C_NUM_0) {
        *out_id = I2C_ID_0;
        return true;
    }
#if (SOC_I2C_UNIT_NUM > 1)
    if (port == I2C_NUM_1) {
        *out_id = I2C_ID_1;
        return true;
    }
#endif
    return false;
}

static esp_err_t map_bk_err(bk_err_t err)
{
    if (err == BK_OK) {
        return ESP_OK;
    }
    if (err == BK_ERR_TIMEOUT) {
        return ESP_ERR_TIMEOUT;
    }
    if (err == BK_ERR_PARAM || err == BK_ERR_NULL_PARAM) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_FAIL;
}
#endif

static esp_err_t backend_bus_init(struct bk_esp_i2c_master_bus *bus)
{
#ifdef BEKEN_PLATFORM
    i2c_id_t id = I2C_ID_0;
    if (!map_port_to_bk_id(bus->port, &id)) {
        return ESP_ERR_INVALID_ARG;
    }

    (void)bk_i2c_driver_init();
    bk_armino_i2c_config_t cfg = {
        .baud_rate = bus->clk_speed_hz,
        .addr_mode = I2C_ADDR_MODE_7BIT,
        .slave_addr = 0x10U,
#if defined(CONFIG_SOC_BK7259) || defined(CONFIG_SOC_BK7259_AP)
        .src_clk = I2C_SCLK_XTAL,
#endif
    };
    return map_bk_err(bk_i2c_init(id, &cfg));
#else
    (void)bus;
    return ESP_OK;
#endif
}

static void backend_bus_deinit(struct bk_esp_i2c_master_bus *bus)
{
#ifdef BEKEN_PLATFORM
    i2c_id_t id = I2C_ID_0;
    if (map_port_to_bk_id(bus->port, &id)) {
        (void)bk_i2c_deinit(id);
    }
#else
    (void)bus;
#endif
}

static esp_err_t backend_set_speed(struct bk_esp_i2c_master_bus *bus, uint32_t speed_hz)
{
    if (speed_hz == 0U || speed_hz == bus->clk_speed_hz) {
        return ESP_OK;
    }
#ifdef BEKEN_PLATFORM
    i2c_id_t id = I2C_ID_0;
    if (!map_port_to_bk_id(bus->port, &id)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = map_bk_err(bk_i2c_set_baud_rate(id, speed_hz));
    if (ret == ESP_OK) {
        bus->clk_speed_hz = speed_hz;
    }
    return ret;
#else
    bus->clk_speed_hz = speed_hz;
    return ESP_OK;
#endif
}

static esp_err_t backend_xfer(struct bk_esp_i2c_master_bus *bus,
                              uint16_t dev_addr,
                              const uint8_t *write_buf,
                              size_t write_len,
                              uint8_t *read_buf,
                              size_t read_len,
                              uint32_t timeout_ms)
{
#ifdef BEKEN_PLATFORM
    i2c_id_t id = I2C_ID_0;
    if (!map_port_to_bk_id(bus->port, &id)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (write_len == 0U && read_len == 0U) {
        uint8_t dummy = 0U;
        return map_bk_err(bk_i2c_master_write(id, dev_addr, &dummy, 0U, timeout_ms));
    }

    if (write_len > 0U && read_len == 0U) {
        return map_bk_err(
            bk_i2c_master_write(id, dev_addr, write_buf, (uint32_t)write_len, timeout_ms));
    }

    if (write_len == 0U && read_len > 0U) {
        return map_bk_err(
            bk_i2c_master_read(id, dev_addr, read_buf, (uint32_t)read_len, timeout_ms));
    }

    if (write_len == 1U || write_len == 2U) {
        i2c_mem_param_t mem_param = {
            .dev_addr = dev_addr,
            .mem_addr = (write_len == 1U)
                            ? (uint32_t)write_buf[0]
                            : (((uint32_t)write_buf[0] << 8U) | (uint32_t)write_buf[1]),
            .mem_addr_size = (write_len == 1U) ? I2C_MEM_ADDR_SIZE_8BIT : I2C_MEM_ADDR_SIZE_16BIT,
            .data = read_buf,
            .data_size = (uint32_t)read_len,
            .timeout_ms = timeout_ms,
        };
        return map_bk_err(bk_i2c_memory_read(id, &mem_param));
    }

    bk_err_t err = bk_i2c_master_write(id, dev_addr, write_buf, (uint32_t)write_len, timeout_ms);
    if (err != BK_OK) {
        return map_bk_err(err);
    }
    return map_bk_err(bk_i2c_master_read(id, dev_addr, read_buf, (uint32_t)read_len, timeout_ms));
#else
    (void)timeout_ms;
    const bk_esp_i2c_mock_entry_t *mock = find_mock(bus->port, dev_addr);
    if (mock == NULL || mock->cb == NULL) {
        return ESP_FAIL;
    }
    return mock->cb(bus->port, dev_addr, write_buf, write_len, read_buf, read_len, mock->user_ctx);
#endif
}

/* --- driver/i2c_master.h implementation --- */

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *bus_config,
                             i2c_master_bus_handle_t *ret_bus_handle)
{
    if (bus_config == NULL || ret_bus_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (bus_config->i2c_port < 0 || bus_config->i2c_port >= I2C_NUM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_master_buses[bus_config->i2c_port] != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    struct bk_esp_i2c_master_bus *bus = (struct bk_esp_i2c_master_bus *)bk_port_calloc(
        1U, sizeof(*bus), BK_MEM_CAP_DEFAULT, "esp_i2c_bus");
    if (bus == NULL) {
        return ESP_ERR_NO_MEM;
    }

    bus->port = (i2c_port_t)bus_config->i2c_port;
    bus->clk_speed_hz = BK_ESP_I2C_DEFAULT_SPEED_HZ;
    bus->owns_hw = true;

    if (bk_port_mutex_create(false, &bus->lock) != BK_OK) {
        bk_port_free(bus);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = backend_bus_init(bus);
    if (ret != ESP_OK) {
        bk_port_mutex_destroy(bus->lock);
        bk_port_free(bus);
        return ret;
    }

    s_master_buses[bus->port] = bus;
    *ret_bus_handle = bus;
    return ESP_OK;
}

esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus_handle)
{
    if (bus_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (bus_handle->port >= 0 && bus_handle->port < I2C_NUM_MAX &&
        s_master_buses[bus_handle->port] == bus_handle) {
        s_master_buses[bus_handle->port] = NULL;
    }

    if (bus_handle->owns_hw) {
        backend_bus_deinit(bus_handle);
    }
    if (bus_handle->lock != NULL) {
        bk_port_mutex_destroy(bus_handle->lock);
    }
    bk_port_free(bus_handle);
    return ESP_OK;
}

esp_err_t i2c_master_get_bus_handle(i2c_port_num_t port_num,
                                    i2c_master_bus_handle_t *ret_handle)
{
    if (ret_handle == NULL || port_num < 0 || port_num >= I2C_NUM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_master_buses[port_num] == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    *ret_handle = s_master_buses[port_num];
    return ESP_OK;
}

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus_handle,
                                    const i2c_device_config_t *dev_config,
                                    i2c_master_dev_handle_t *ret_handle)
{
    if (bus_handle == NULL || dev_config == NULL || ret_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    struct bk_esp_i2c_master_dev *dev = (struct bk_esp_i2c_master_dev *)bk_port_calloc(
        1U, sizeof(*dev), BK_MEM_CAP_DEFAULT, "esp_i2c_dev");
    if (dev == NULL) {
        return ESP_ERR_NO_MEM;
    }

    dev->bus = bus_handle;
    dev->addr_len = dev_config->dev_addr_length;
    dev->dev_addr = dev_config->device_address;
    dev->scl_speed_hz =
        (dev_config->scl_speed_hz != 0U) ? dev_config->scl_speed_hz : bus_handle->clk_speed_hz;

    *ret_handle = dev;
    return ESP_OK;
}

esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    bk_port_free(handle);
    return ESP_OK;
}

esp_err_t i2c_master_probe(i2c_master_bus_handle_t bus_handle,
                           uint16_t address,
                           int xfer_timeout_ms)
{
    if (bus_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = normalize_timeout_ms(xfer_timeout_ms);
    if (bk_port_mutex_lock(bus_handle->lock, timeout_ms) != BK_OK) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = backend_xfer(bus_handle, address, NULL, 0U, NULL, 0U, timeout_ms);
    (void)bk_port_mutex_unlock(bus_handle->lock);
    return ret;
}

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t i2c_dev,
                              const uint8_t *write_buffer,
                              size_t write_size,
                              int xfer_timeout_ms)
{
    if (i2c_dev == NULL || i2c_dev->bus == NULL || (write_size > 0U && write_buffer == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = normalize_timeout_ms(xfer_timeout_ms);
    if (bk_port_mutex_lock(i2c_dev->bus->lock, timeout_ms) != BK_OK) {
        return ESP_ERR_TIMEOUT;
    }
    (void)backend_set_speed(i2c_dev->bus, i2c_dev->scl_speed_hz);
    esp_err_t ret = backend_xfer(
        i2c_dev->bus, i2c_dev->dev_addr, write_buffer, write_size, NULL, 0U, timeout_ms);
    (void)bk_port_mutex_unlock(i2c_dev->bus->lock);
    return ret;
}

esp_err_t i2c_master_receive(i2c_master_dev_handle_t i2c_dev,
                             uint8_t *read_buffer,
                             size_t read_size,
                             int xfer_timeout_ms)
{
    if (i2c_dev == NULL || i2c_dev->bus == NULL || (read_size > 0U && read_buffer == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = normalize_timeout_ms(xfer_timeout_ms);
    if (bk_port_mutex_lock(i2c_dev->bus->lock, timeout_ms) != BK_OK) {
        return ESP_ERR_TIMEOUT;
    }
    (void)backend_set_speed(i2c_dev->bus, i2c_dev->scl_speed_hz);
    esp_err_t ret = backend_xfer(
        i2c_dev->bus, i2c_dev->dev_addr, NULL, 0U, read_buffer, read_size, timeout_ms);
    (void)bk_port_mutex_unlock(i2c_dev->bus->lock);
    return ret;
}

esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t i2c_dev,
                                      const uint8_t *write_buffer,
                                      size_t write_size,
                                      uint8_t *read_buffer,
                                      size_t read_size,
                                      int xfer_timeout_ms)
{
    if (i2c_dev == NULL || i2c_dev->bus == NULL ||
        (write_size > 0U && write_buffer == NULL) ||
        (read_size > 0U && read_buffer == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = normalize_timeout_ms(xfer_timeout_ms);
    if (bk_port_mutex_lock(i2c_dev->bus->lock, timeout_ms) != BK_OK) {
        return ESP_ERR_TIMEOUT;
    }
    (void)backend_set_speed(i2c_dev->bus, i2c_dev->scl_speed_hz);
    esp_err_t ret = backend_xfer(
        i2c_dev->bus, i2c_dev->dev_addr, write_buffer, write_size, read_buffer, read_size, timeout_ms);
    (void)bk_port_mutex_unlock(i2c_dev->bus->lock);
    return ret;
}

/* --- i2c_bus.h implementation --- */

i2c_bus_handle_t i2c_bus_create(i2c_port_t port, const i2c_config_t *conf)
{
    if (port < 0 || port >= I2C_NUM_MAX || conf == NULL) {
        return NULL;
    }

    uint32_t clk_speed = (conf->master.clk_speed != 0U)
                             ? conf->master.clk_speed
                             : BK_ESP_I2C_DEFAULT_SPEED_HZ;

    if (s_i2c_buses[port] != NULL) {
        bk_esp_i2c_bus_obj_t *existing = s_i2c_buses[port];
        if (bk_port_mutex_lock(existing->master_bus->lock, BK_ESP_I2C_DEFAULT_TIMEOUT_MS) == BK_OK) {
            (void)backend_set_speed(existing->master_bus, clk_speed);
            existing->clk_speed_hz = clk_speed;
            (void)bk_port_mutex_unlock(existing->master_bus->lock);
        }
        existing->ref_count++;
        return (i2c_bus_handle_t)existing;
    }

    i2c_master_bus_handle_t master_bus = NULL;
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = port,
        .sda_io_num = conf->sda_io_num,
        .scl_io_num = conf->scl_io_num,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = {
            .enable_internal_pullup = (conf->sda_pullup_en && conf->scl_pullup_en) ? 1U : 0U,
            .allow_pd = 0U,
        },
    };

    if (i2c_new_master_bus(&bus_cfg, &master_bus) != ESP_OK) {
        return NULL;
    }

    (void)backend_set_speed(master_bus, clk_speed);

    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)bk_port_calloc(
        1U, sizeof(*bus), BK_MEM_CAP_DEFAULT, "i2c_bus_obj");
    if (bus == NULL) {
        (void)i2c_del_master_bus(master_bus);
        return NULL;
    }

    bus->master_bus = master_bus;
    bus->port = port;
    bus->clk_speed_hz = clk_speed;
    bus->dev_count = 0U;
    bus->ref_count = 1U;
    s_i2c_buses[port] = bus;
    return (i2c_bus_handle_t)bus;
}

esp_err_t i2c_bus_delete(i2c_bus_handle_t *p_bus_handle)
{
    if (p_bus_handle == NULL || *p_bus_handle == NULL) {
        return ESP_FAIL;
    }

    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)(*p_bus_handle);
    if (bus->ref_count > 1U) {
        bus->ref_count--;
        *p_bus_handle = NULL;
        return ESP_OK;
    }

    if (bus->port >= 0 && bus->port < I2C_NUM_MAX && s_i2c_buses[bus->port] == bus) {
        s_i2c_buses[bus->port] = NULL;
    }

    esp_err_t ret = i2c_del_master_bus(bus->master_bus);
    bk_port_free(bus);
    *p_bus_handle = NULL;
    return (ret == ESP_OK) ? ESP_OK : ESP_FAIL;
}

i2c_master_bus_handle_t i2c_bus_get_internal_bus_handle(i2c_bus_handle_t bus_handle)
{
    if (bus_handle == NULL) {
        return NULL;
    }
    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)bus_handle;
    return bus->master_bus;
}

uint8_t i2c_bus_scan(i2c_bus_handle_t bus_handle, uint8_t *buf, uint8_t num)
{
    if (bus_handle == NULL) {
        return 0U;
    }
    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)bus_handle;
    uint8_t found = 0U;

    for (uint8_t addr = 1U; addr < 127U; ++addr) {
        if (i2c_master_probe(bus->master_bus, addr, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS) == ESP_OK) {
            if (buf != NULL && found < num) {
                buf[found] = addr;
            }
            found++;
        }
    }
    return found;
}

uint32_t i2c_bus_get_current_clk_speed(i2c_bus_handle_t bus_handle)
{
    if (bus_handle == NULL) {
        return 0U;
    }
    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)bus_handle;
    return bus->master_bus->clk_speed_hz;
}

uint8_t i2c_bus_get_created_device_num(i2c_bus_handle_t bus_handle)
{
    if (bus_handle == NULL) {
        return 0U;
    }
    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)bus_handle;
    return bus->dev_count;
}

i2c_bus_device_handle_t i2c_bus_device_create(i2c_bus_handle_t bus_handle,
                                              uint8_t dev_addr,
                                              uint32_t clk_speed)
{
    if (bus_handle == NULL || dev_addr == NULL_I2C_DEV_ADDR) {
        return NULL;
    }
    bk_esp_i2c_bus_obj_t *bus = (bk_esp_i2c_bus_obj_t *)bus_handle;

    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)bk_port_calloc(
        1U, sizeof(*dev), BK_MEM_CAP_DEFAULT, "i2c_bus_dev");
    if (dev == NULL) {
        return NULL;
    }

    uint32_t speed = (clk_speed != 0U) ? clk_speed : bus->clk_speed_hz;
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = dev_addr,
        .scl_speed_hz = speed,
        .scl_wait_us = 0U,
        .flags = { .disable_ack_check = 0U },
    };

    if (i2c_master_bus_add_device(bus->master_bus, &dev_cfg, &dev->master_dev) != ESP_OK) {
        bk_port_free(dev);
        return NULL;
    }

    dev->bus = bus;
    dev->dev_addr = dev_addr;
    dev->clk_speed_hz = speed;
    bus->dev_count++;
    return (i2c_bus_device_handle_t)dev;
}

esp_err_t i2c_bus_device_delete(i2c_bus_device_handle_t *p_dev_handle)
{
    if (p_dev_handle == NULL || *p_dev_handle == NULL) {
        return ESP_FAIL;
    }

    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)(*p_dev_handle);
    if (dev->bus != NULL && dev->bus->dev_count > 0U) {
        dev->bus->dev_count--;
    }

    esp_err_t ret = i2c_master_bus_rm_device(dev->master_dev);
    bk_port_free(dev);
    *p_dev_handle = NULL;
    return (ret == ESP_OK) ? ESP_OK : ESP_FAIL;
}

uint8_t i2c_bus_device_get_address(i2c_bus_device_handle_t dev_handle)
{
    if (dev_handle == NULL) {
        return NULL_I2C_DEV_ADDR;
    }
    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)dev_handle;
    return dev->dev_addr;
}

esp_err_t i2c_bus_read_bytes(i2c_bus_device_handle_t dev_handle,
                             uint8_t mem_address,
                             size_t data_len,
                             uint8_t *data)
{
    if (dev_handle == NULL || data == NULL || data_len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)dev_handle;

    if (mem_address == NULL_I2C_MEM_ADDR) {
        return i2c_master_receive(dev->master_dev, data, data_len, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
    }
    return i2c_master_transmit_receive(
        dev->master_dev, &mem_address, 1U, data, data_len, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
}

esp_err_t i2c_bus_read_byte(i2c_bus_device_handle_t dev_handle,
                            uint8_t mem_address,
                            uint8_t *data)
{
    return i2c_bus_read_bytes(dev_handle, mem_address, 1U, data);
}

esp_err_t i2c_bus_read_bit(i2c_bus_device_handle_t dev_handle,
                           uint8_t mem_address,
                           uint8_t bit_num,
                           uint8_t *data)
{
    if (bit_num > 7U || data == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t byte = 0U;
    esp_err_t ret = i2c_bus_read_byte(dev_handle, mem_address, &byte);
    if (ret != ESP_OK) {
        return ret;
    }
    *data = ((byte & (uint8_t)(1U << bit_num)) != 0U) ? 1U : 0U;
    return ESP_OK;
}

esp_err_t i2c_bus_read_bits(i2c_bus_device_handle_t dev_handle,
                            uint8_t mem_address,
                            uint8_t bit_start,
                            uint8_t length,
                            uint8_t *data)
{
    if (data == NULL || length == 0U || length > 8U || bit_start > 7U ||
        (bit_start + 1U) < length) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t byte = 0U;
    esp_err_t ret = i2c_bus_read_byte(dev_handle, mem_address, &byte);
    if (ret != ESP_OK) {
        return ret;
    }
    uint8_t shift = (uint8_t)(bit_start - length + 1U);
    uint8_t mask = (uint8_t)(((1U << length) - 1U) << shift);
    *data = (uint8_t)((byte & mask) >> shift);
    return ESP_OK;
}

static esp_err_t write_with_prefix(i2c_master_dev_handle_t master_dev,
                                   const uint8_t *prefix,
                                   size_t prefix_len,
                                   const uint8_t *data,
                                   size_t data_len)
{
    size_t total = prefix_len + data_len;
    uint8_t stack_buf[BK_ESP_I2C_STACK_BUF_MAX];
    uint8_t *buf = stack_buf;

    if (total > sizeof(stack_buf)) {
        buf = (uint8_t *)bk_port_malloc(total, BK_MEM_CAP_DEFAULT, "i2c_tx_buf");
        if (buf == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (prefix_len > 0U) {
        memcpy(buf, prefix, prefix_len);
    }
    if (data_len > 0U) {
        memcpy(buf + prefix_len, data, data_len);
    }

    esp_err_t ret = i2c_master_transmit(master_dev, buf, total, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
    if (buf != stack_buf) {
        bk_port_free(buf);
    }
    return ret;
}

esp_err_t i2c_bus_write_bytes(i2c_bus_device_handle_t dev_handle,
                              uint8_t mem_address,
                              size_t data_len,
                              const uint8_t *data)
{
    if (dev_handle == NULL || (data_len > 0U && data == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)dev_handle;

    if (mem_address == NULL_I2C_MEM_ADDR) {
        return i2c_master_transmit(dev->master_dev, data, data_len, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
    }
    return write_with_prefix(dev->master_dev, &mem_address, 1U, data, data_len);
}

esp_err_t i2c_bus_write_byte(i2c_bus_device_handle_t dev_handle,
                             uint8_t mem_address,
                             uint8_t data)
{
    return i2c_bus_write_bytes(dev_handle, mem_address, 1U, &data);
}

esp_err_t i2c_bus_write_bit(i2c_bus_device_handle_t dev_handle,
                            uint8_t mem_address,
                            uint8_t bit_num,
                            uint8_t data)
{
    if (bit_num > 7U) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t byte = 0U;
    esp_err_t ret = i2c_bus_read_byte(dev_handle, mem_address, &byte);
    if (ret != ESP_OK) {
        return ret;
    }
    byte = (data != 0U) ? (uint8_t)(byte | (1U << bit_num)) : (uint8_t)(byte & ~(1U << bit_num));
    return i2c_bus_write_byte(dev_handle, mem_address, byte);
}

esp_err_t i2c_bus_write_bits(i2c_bus_device_handle_t dev_handle,
                             uint8_t mem_address,
                             uint8_t bit_start,
                             uint8_t length,
                             uint8_t data)
{
    if (length == 0U || length > 8U || bit_start > 7U || (bit_start + 1U) < length) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t byte = 0U;
    esp_err_t ret = i2c_bus_read_byte(dev_handle, mem_address, &byte);
    if (ret != ESP_OK) {
        return ret;
    }
    uint8_t shift = (uint8_t)(bit_start - length + 1U);
    uint8_t mask = (uint8_t)(((1U << length) - 1U) << shift);
    uint8_t val = (uint8_t)((data << shift) & mask);
    byte = (uint8_t)((byte & ~mask) | val);
    return i2c_bus_write_byte(dev_handle, mem_address, byte);
}

esp_err_t i2c_bus_write_reg16(i2c_bus_device_handle_t dev_handle,
                              uint16_t mem_address,
                              size_t data_len,
                              const uint8_t *data)
{
    if (dev_handle == NULL || (data_len > 0U && data == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)dev_handle;

    if (mem_address == NULL_I2C_MEM_16BIT_ADDR) {
        return i2c_master_transmit(dev->master_dev, data, data_len, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
    }
    uint8_t addr_be[2] = {
        (uint8_t)((mem_address >> 8U) & 0xFFU),
        (uint8_t)(mem_address & 0xFFU),
    };
    return write_with_prefix(dev->master_dev, addr_be, 2U, data, data_len);
}

esp_err_t i2c_bus_read_reg16(i2c_bus_device_handle_t dev_handle,
                             uint16_t mem_address,
                             size_t data_len,
                             uint8_t *data)
{
    if (dev_handle == NULL || data == NULL || data_len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    bk_esp_i2c_dev_obj_t *dev = (bk_esp_i2c_dev_obj_t *)dev_handle;

    if (mem_address == NULL_I2C_MEM_16BIT_ADDR) {
        return i2c_master_receive(dev->master_dev, data, data_len, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
    }
    uint8_t addr_be[2] = {
        (uint8_t)((mem_address >> 8U) & 0xFFU),
        (uint8_t)(mem_address & 0xFFU),
    };
    return i2c_master_transmit_receive(
        dev->master_dev, addr_be, 2U, data, data_len, (int)BK_ESP_I2C_DEFAULT_TIMEOUT_MS);
}
