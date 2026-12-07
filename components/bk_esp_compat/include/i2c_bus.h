/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_OPEN_FRAMEWORK_I2C_BUS_H
#define BK_OPEN_FRAMEWORK_I2C_BUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NULL_I2C_MEM_ADDR       0xFF
#define NULL_I2C_MEM_16BIT_ADDR 0xFFFF
#define NULL_I2C_DEV_ADDR       0xFF

typedef void *i2c_bus_handle_t;
typedef void *i2c_bus_device_handle_t;
typedef void *i2c_cmd_handle_t;

typedef struct {
    i2c_mode_t mode;
    int sda_io_num;
    int scl_io_num;
    bool sda_pullup_en;
    bool scl_pullup_en;
    struct {
        uint32_t clk_speed;
    } master;
    uint32_t clk_flags;
} i2c_config_t;

i2c_bus_handle_t i2c_bus_create(i2c_port_t port, const i2c_config_t *conf);
esp_err_t i2c_bus_delete(i2c_bus_handle_t *p_bus_handle);
i2c_master_bus_handle_t i2c_bus_get_internal_bus_handle(i2c_bus_handle_t bus_handle);

uint8_t i2c_bus_scan(i2c_bus_handle_t bus_handle, uint8_t *buf, uint8_t num);
uint32_t i2c_bus_get_current_clk_speed(i2c_bus_handle_t bus_handle);
uint8_t i2c_bus_get_created_device_num(i2c_bus_handle_t bus_handle);

i2c_bus_device_handle_t i2c_bus_device_create(i2c_bus_handle_t bus_handle,
                                              uint8_t dev_addr,
                                              uint32_t clk_speed);
esp_err_t i2c_bus_device_delete(i2c_bus_device_handle_t *p_dev_handle);
uint8_t i2c_bus_device_get_address(i2c_bus_device_handle_t dev_handle);

esp_err_t i2c_bus_read_byte(i2c_bus_device_handle_t dev_handle,
                            uint8_t mem_address,
                            uint8_t *data);
esp_err_t i2c_bus_read_bytes(i2c_bus_device_handle_t dev_handle,
                             uint8_t mem_address,
                             size_t data_len,
                             uint8_t *data);
esp_err_t i2c_bus_read_bit(i2c_bus_device_handle_t dev_handle,
                           uint8_t mem_address,
                           uint8_t bit_num,
                           uint8_t *data);
esp_err_t i2c_bus_read_bits(i2c_bus_device_handle_t dev_handle,
                            uint8_t mem_address,
                            uint8_t bit_start,
                            uint8_t length,
                            uint8_t *data);

esp_err_t i2c_bus_write_byte(i2c_bus_device_handle_t dev_handle,
                             uint8_t mem_address,
                             uint8_t data);
esp_err_t i2c_bus_write_bytes(i2c_bus_device_handle_t dev_handle,
                              uint8_t mem_address,
                              size_t data_len,
                              const uint8_t *data);
esp_err_t i2c_bus_write_bit(i2c_bus_device_handle_t dev_handle,
                            uint8_t mem_address,
                            uint8_t bit_num,
                            uint8_t data);
esp_err_t i2c_bus_write_bits(i2c_bus_device_handle_t dev_handle,
                             uint8_t mem_address,
                             uint8_t bit_start,
                             uint8_t length,
                             uint8_t data);

esp_err_t i2c_bus_write_reg16(i2c_bus_device_handle_t dev_handle,
                              uint16_t mem_address,
                              size_t data_len,
                              const uint8_t *data);
esp_err_t i2c_bus_read_reg16(i2c_bus_device_handle_t dev_handle,
                             uint16_t mem_address,
                             size_t data_len,
                             uint8_t *data);

/**
 * @brief Host-simulation mock I2C transfer callback.
 *
 * Called on Host posix_sim for all i2c_master_* and i2c_bus_* transfers.
 * - Probe: write_len == 0 && read_len == 0 (return ESP_OK for ACK, != ESP_OK for NACK).
 * - Transmit: write_len > 0 && read_len == 0.
 * - Receive: write_len == 0 && read_len > 0.
 * - Transmit-Receive (register read): write_len > 0 && read_len > 0.
 */
typedef esp_err_t (*bk_esp_i2c_mock_xfer_cb_t)(i2c_port_t port,
                                               uint16_t dev_addr,
                                               const uint8_t *write_buf,
                                               size_t write_len,
                                               uint8_t *read_buf,
                                               size_t read_len,
                                               void *user_ctx);

esp_err_t bk_esp_i2c_register_mock(i2c_port_t port,
                                   uint16_t dev_addr,
                                   bk_esp_i2c_mock_xfer_cb_t cb,
                                   void *user_ctx);

void bk_esp_i2c_clear_mocks(void);

#ifdef __cplusplus
}
#endif

#endif /* BK_OPEN_FRAMEWORK_I2C_BUS_H */
