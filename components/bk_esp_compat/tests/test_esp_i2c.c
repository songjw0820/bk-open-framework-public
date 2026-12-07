/* SPDX-License-Identifier: Apache-2.0 */
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "i2c_bus.h"

#include "../../../tests/host_check.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t regs[256];
    uint8_t last_raw[16];
    size_t last_raw_len;
} mock_reg_dev_t;

static esp_err_t mock_reg8_cb(i2c_port_t port,
                              uint16_t dev_addr,
                              const uint8_t *write_buf,
                              size_t write_len,
                              uint8_t *read_buf,
                              size_t read_len,
                              void *user_ctx)
{
    (void)port;
    (void)dev_addr;
    mock_reg_dev_t *dev = (mock_reg_dev_t *)user_ctx;

    if (write_len == 0U && read_len == 0U) {
        return ESP_OK; /* Probe ACK */
    }
    if (write_len > 0U && read_len > 0U) {
        uint8_t reg = write_buf[0];
        for (size_t i = 0; i < read_len; ++i) {
            read_buf[i] = dev->regs[(uint8_t)(reg + i)];
        }
        return ESP_OK;
    }
    if (write_len > 0U && read_len == 0U) {
        if (write_len == 1U) {
            dev->last_raw[0] = write_buf[0];
            dev->last_raw_len = 1U;
            return ESP_OK;
        }
        uint8_t reg = write_buf[0];
        for (size_t i = 1U; i < write_len; ++i) {
            dev->regs[(uint8_t)(reg + i - 1U)] = write_buf[i];
        }
        return ESP_OK;
    }
    if (write_len == 0U && read_len > 0U) {
        for (size_t i = 0; i < read_len; ++i) {
            read_buf[i] = dev->regs[i];
        }
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

typedef struct {
    uint8_t mem[512];
} mock_reg16_dev_t;

static esp_err_t mock_reg16_cb(i2c_port_t port,
                               uint16_t dev_addr,
                               const uint8_t *write_buf,
                               size_t write_len,
                               uint8_t *read_buf,
                               size_t read_len,
                               void *user_ctx)
{
    (void)port;
    (void)dev_addr;
    mock_reg16_dev_t *dev = (mock_reg16_dev_t *)user_ctx;

    if (write_len == 0U && read_len == 0U) {
        return ESP_OK;
    }
    if (write_len == 2U && read_len > 0U) {
        uint16_t addr = (uint16_t)(((uint16_t)write_buf[0] << 8U) | write_buf[1]);
        if ((size_t)addr + read_len > sizeof(dev->mem)) {
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(read_buf, &dev->mem[addr], read_len);
        return ESP_OK;
    }
    if (write_len >= 2U && read_len == 0U) {
        uint16_t addr = (uint16_t)(((uint16_t)write_buf[0] << 8U) | write_buf[1]);
        size_t payload = write_len - 2U;
        if ((size_t)addr + payload > sizeof(dev->mem)) {
            return ESP_ERR_INVALID_ARG;
        }
        if (payload > 0U) {
            memcpy(&dev->mem[addr], write_buf + 2, payload);
        }
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

static void test_i2c_bus_and_devices(void)
{
    bk_esp_i2c_clear_mocks();

    mock_reg_dev_t mpu6050 = {0};
    mpu6050.regs[0x75] = 0x68U; /* WHO_AM_I */
    mpu6050.regs[0x6B] = 0x40U; /* PWR_MGMT_1 (sleep bit set) */

    mock_reg16_dev_t eeprom = {0};

    ESP_ERROR_CHECK(bk_esp_i2c_register_mock(I2C_NUM_0, 0x68U, mock_reg8_cb, &mpu6050));
    ESP_ERROR_CHECK(bk_esp_i2c_register_mock(I2C_NUM_0, 0x50U, mock_reg16_cb, &eeprom));

    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = 20,
        .scl_io_num = 21,
        .sda_pullup_en = true,
        .scl_pullup_en = true,
        .master.clk_speed = 400000U,
    };

    i2c_bus_handle_t bus = i2c_bus_create(I2C_NUM_0, &conf);
    CHECK(bus != NULL);
    CHECK(i2c_bus_get_current_clk_speed(bus) == 400000U);
    CHECK(i2c_bus_get_internal_bus_handle(bus) != NULL);

    /* Singleton reuse on same port */
    i2c_bus_handle_t bus_dup = i2c_bus_create(I2C_NUM_0, &conf);
    CHECK(bus_dup == bus);

    /* Scan bus */
    uint8_t addrs[8] = {0};
    uint8_t found = i2c_bus_scan(bus, addrs, 8U);
    CHECK(found == 2U);
    CHECK(addrs[0] == 0x50U);
    CHECK(addrs[1] == 0x68U);

    /* Device create & 8-bit register R/W */
    i2c_bus_device_handle_t imu = i2c_bus_device_create(bus, 0x68U, 0U);
    CHECK(imu != NULL);
    CHECK(i2c_bus_device_get_address(imu) == 0x68U);
    CHECK(i2c_bus_get_created_device_num(bus) == 1U);

    uint8_t whoami = 0U;
    ESP_ERROR_CHECK(i2c_bus_read_byte(imu, 0x75U, &whoami));
    CHECK(whoami == 0x68U);

    /* Bit operations */
    uint8_t sleep_bit = 0U;
    ESP_ERROR_CHECK(i2c_bus_read_bit(imu, 0x6BU, 6U, &sleep_bit));
    CHECK(sleep_bit == 1U);
    ESP_ERROR_CHECK(i2c_bus_write_bit(imu, 0x6BU, 6U, 0U));
    CHECK(mpu6050.regs[0x6B] == 0x00U);

    ESP_ERROR_CHECK(i2c_bus_write_bits(imu, 0x1BU, 4U, 2U, 0x03U));
    uint8_t fs_sel = 0U;
    ESP_ERROR_CHECK(i2c_bus_read_bits(imu, 0x1BU, 4U, 2U, &fs_sel));
    CHECK(fs_sel == 0x03U);

    /* Burst R/W */
    const uint8_t tx_burst[3] = {0xAAU, 0xBBU, 0xCCU};
    uint8_t rx_burst[3] = {0};
    ESP_ERROR_CHECK(i2c_bus_write_bytes(imu, 0x10U, sizeof(tx_burst), tx_burst));
    ESP_ERROR_CHECK(i2c_bus_read_bytes(imu, 0x10U, sizeof(rx_burst), rx_burst));
    CHECK(memcmp(tx_burst, rx_burst, sizeof(tx_burst)) == 0);

    /* Raw transfer without register address */
    ESP_ERROR_CHECK(i2c_bus_write_byte(imu, NULL_I2C_MEM_ADDR, 0x5AU));
    CHECK(mpu6050.last_raw_len == 1U && mpu6050.last_raw[0] == 0x5AU);

    /* 16-bit register R/W */
    i2c_bus_device_handle_t mem_dev = i2c_bus_device_create(bus, 0x50U, 100000U);
    CHECK(mem_dev != NULL);
    const uint8_t eep_wr[4] = {0x11U, 0x22U, 0x33U, 0x44U};
    uint8_t eep_rd[4] = {0};
    ESP_ERROR_CHECK(i2c_bus_write_reg16(mem_dev, 0x0120U, sizeof(eep_wr), eep_wr));
    ESP_ERROR_CHECK(i2c_bus_read_reg16(mem_dev, 0x0120U, sizeof(eep_rd), eep_rd));
    CHECK(memcmp(eep_wr, eep_rd, sizeof(eep_wr)) == 0);

    /* Unregistered address fails */
    i2c_bus_device_handle_t missing = i2c_bus_device_create(bus, 0x42U, 0U);
    uint8_t dummy = 0U;
    CHECK(i2c_bus_read_byte(missing, 0x00U, &dummy) != ESP_OK);

    ESP_ERROR_CHECK(i2c_bus_device_delete(&missing));
    ESP_ERROR_CHECK(i2c_bus_device_delete(&mem_dev));
    ESP_ERROR_CHECK(i2c_bus_device_delete(&imu));
    CHECK(i2c_bus_get_created_device_num(bus) == 0U);

    ESP_ERROR_CHECK(i2c_bus_delete(&bus_dup));
    CHECK(bus_dup == NULL);
    ESP_ERROR_CHECK(i2c_bus_delete(&bus));
    CHECK(bus == NULL);
}

static void test_i2c_master_v5_api(void)
{
    bk_esp_i2c_clear_mocks();

    mock_reg_dev_t touch = {0};
    touch.regs[0xA8] = 0x11U; /* FocalTech vendor ID */
    ESP_ERROR_CHECK(bk_esp_i2c_register_mock(I2C_NUM_1, 0x38U, mock_reg8_cb, &touch));

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1,
        .sda_io_num = 10,
        .scl_io_num = 11,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = { .enable_internal_pullup = 1 },
    };
    i2c_master_bus_handle_t bus = NULL;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));

    i2c_master_bus_handle_t fetched = NULL;
    ESP_ERROR_CHECK(i2c_master_get_bus_handle(I2C_NUM_1, &fetched));
    CHECK(fetched == bus);

    ESP_ERROR_CHECK(i2c_master_probe(bus, 0x38U, 100));
    CHECK(i2c_master_probe(bus, 0x39U, 100) != ESP_OK);

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x38U,
        .scl_speed_hz = 400000U,
    };
    i2c_master_dev_handle_t dev = NULL;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &dev));

    uint8_t reg = 0xA8U;
    uint8_t val = 0U;
    ESP_ERROR_CHECK(i2c_master_transmit_receive(dev, &reg, 1U, &val, 1U, 100));
    CHECK(val == 0x11U);

    const uint8_t wr[2] = {0x80U, 0x25U};
    ESP_ERROR_CHECK(i2c_master_transmit(dev, wr, sizeof(wr), 100));
    CHECK(touch.regs[0x80] == 0x25U);

    ESP_ERROR_CHECK(i2c_master_bus_rm_device(dev));
    ESP_ERROR_CHECK(i2c_del_master_bus(bus));
}

int main(void)
{
    test_i2c_bus_and_devices();
    test_i2c_master_v5_api();
    printf("test_esp_i2c: all tests passed!\n");
    return 0;
}
