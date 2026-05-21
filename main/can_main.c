#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"

#include "driver/gpio.h"
#include "driver/twai.h"

#define TAG "TWAI_EXAMPLE"

// 사용 핀 설정
#define CAN_TX_GPIO GPIO_NUM_22
#define CAN_RX_GPIO GPIO_NUM_21

// 송신할 CAN ID
#define TX_CAN_ID   0x801

static void can_recovery_check(void)
{
    twai_status_info_t status;
    twai_get_status_info(&status);

    // Bus-Off 상태 감지
    if (status.state == TWAI_STATE_BUS_OFF) {
        ESP_LOGE(TAG, "CAN BUS-OFF detected. Start recovery...");

        esp_err_t ret = twai_initiate_recovery();

        if (ret == ESP_OK) {
            ESP_LOGW(TAG, "TWAI recovery initiated");
        } else if (ret == ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "Recovery already in progress or invalid state");
        } else {
            ESP_LOGE(TAG, "twai_initiate_recovery failed: %s", esp_err_to_name(ret));
            return;
        }
    }

    // 복구 진행 중이면 STOPPED 상태가 될 때까지 확인
    twai_get_status_info(&status);

    if (status.state == TWAI_STATE_RECOVERING) {
        ESP_LOGW(TAG, "TWAI recovering...");

        int retry = 0;

        while (retry < 100) {
            twai_get_status_info(&status);

            if (status.state == TWAI_STATE_STOPPED) {
                ESP_LOGW(TAG, "TWAI recovery completed. Restarting driver...");

                esp_err_t ret = twai_start();

                if (ret == ESP_OK) {
                    ESP_LOGI(TAG, "TWAI restarted successfully");
                } else {
                    ESP_LOGE(TAG, "twai_start failed after recovery: %s", esp_err_to_name(ret));
                }

                return;
            }

            vTaskDelay(pdMS_TO_TICKS(10));
            retry++;
        }

        ESP_LOGE(TAG, "TWAI recovery timeout");
    }

    // 혹시 STOPPED 상태이면 다시 시작
    twai_get_status_info(&status);

    if (status.state == TWAI_STATE_STOPPED) {
        ESP_LOGW(TAG, "TWAI is stopped. Restarting...");

        esp_err_t ret = twai_start();

        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "TWAI restarted");
        } else {
            ESP_LOGE(TAG, "twai_start failed: %s", esp_err_to_name(ret));
        }
    }
}

static void can_init(void)
{
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
        CAN_TX_GPIO,
        CAN_RX_GPIO,
        TWAI_MODE_NORMAL
    );

    g_config.tx_queue_len = 10;
    g_config.rx_queue_len = 10;

    // 현재는 125 kbps 설정
    // PCAN/VESC가 500 kbps면 아래 줄을 TWAI_TIMING_CONFIG_500KBITS()로 변경해야 함
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_125KBITS();
    // twai_timing_config_t t_config = TWAI_TIMING_CONFIG_500KBITS();

    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t ret = twai_driver_install(&g_config, &t_config, &f_config);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "TWAI driver installed");
    } else {
        ESP_LOGE(TAG, "Failed to install TWAI driver: %s", esp_err_to_name(ret));
        return;
    }

    ret = twai_start();

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "TWAI driver started");
    } else {
        ESP_LOGE(TAG, "Failed to start TWAI driver: %s", esp_err_to_name(ret));
    }
}

static esp_err_t can_send_message(uint32_t can_id,
                                  bool is_extended,
                                  const uint8_t *data,
                                  uint8_t dlc,
                                  TickType_t timeout_ticks)
{
    if (dlc > 8) {
        ESP_LOGE(TAG, "Invalid DLC: %d", dlc);
        return ESP_ERR_INVALID_ARG;
    }

    twai_status_info_t status;
    twai_get_status_info(&status);

    // 송신 전에 TWAI 상태 확인
    if (status.state != TWAI_STATE_RUNNING) {
        ESP_LOGW(TAG, "TWAI is not running. State:%d", status.state);

        can_recovery_check();

        return ESP_ERR_INVALID_STATE;
    }

    twai_message_t tx_msg = {0};

    tx_msg.identifier = can_id;
    tx_msg.extd = is_extended ? 1 : 0;
    tx_msg.rtr = 0;
    tx_msg.data_length_code = dlc;

    if (data != NULL && dlc > 0) {
        memcpy(tx_msg.data, data, dlc);
    }

    esp_err_t ret = twai_transmit(&tx_msg, timeout_ticks);

    twai_get_status_info(&status);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG,
                 "CAN TX Queued - ID: 0x%08lX, %s, DLC:%d",
                 tx_msg.identifier,
                 tx_msg.extd ? "Extended" : "Standard",
                 tx_msg.data_length_code);

        ESP_LOG_BUFFER_HEX(TAG, tx_msg.data, dlc);
    } else {
        ESP_LOGE(TAG, "CAN TX Failed: %s", esp_err_to_name(ret));

        can_recovery_check();
    }

    ESP_LOGI(TAG,
             "State:%d, TX err:%lu, RX err:%lu, Bus err:%lu, TX failed:%lu, Arb lost:%lu",
             status.state,
             status.tx_error_counter,
             status.rx_error_counter,
             status.bus_error_count,
             status.tx_failed_count,
             status.arb_lost_count);

    return ret;
}

static void can_receive_task(void *arg)
{
    twai_message_t rx_msg;

    while (1) {
        esp_err_t ret = twai_receive(&rx_msg, pdMS_TO_TICKS(1000));

        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "CAN Message Received");

            // Standard / Extended ID 구분
            // if (rx_msg.extd) {
            //     ESP_LOGI(TAG, "Frame Type: Extended 29-bit");
            //     ESP_LOGI(TAG, "ID: 0x%08lX", rx_msg.identifier);
            // } else {
            //     ESP_LOGI(TAG, "Frame Type: Standard 11-bit");
            //     ESP_LOGI(TAG, "ID: 0x%03lX", rx_msg.identifier);
            // }

            // 데이터 출력
            if (!rx_msg.rtr) {
                printf("Data: ");
                for (int i = 0; i < rx_msg.data_length_code; i++) {
                    printf("%02X ", rx_msg.data[i]);
                }
                printf("\n");
            }

            printf("%02X %02X", rx_msg.data[2],rx_msg.data[3]);
            printf("--------------------------------\n");
            
        }
        else if (ret == ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "CAN receive timeout");
        }
        else {
            ESP_LOGE(TAG, "twai_receive failed: %s", esp_err_to_name(ret));
        }
    }
}


void app_main(void)
{
    can_init();

    xTaskCreate(can_receive_task, "can_receive_task", 4096, NULL, 5, NULL);

    while (1) {
        uint8_t data[4] = {
            0x00,
            0x00,
            0x27,
            0x10
        };

        can_send_message(
            0x0001,              // 0001, 00 : duty 제어, 01 : id 
            true,                   // true: Extended 29-bit, false: Standard 11-bit
            data,                   // 보낼 데이터
            4,                      // DLC
            pdMS_TO_TICKS(1000)     // 송신 대기 시간
        );

        vTaskDelay(pdMS_TO_TICKS(1000));

        data[2] = 0x00;
        data[3] = 0x00;

        can_send_message(
            0x0001,              // 0001, 00 : duty 제어, 01 : id 
            true,                   // true: Extended 29-bit, false: Standard 11-bit
            data,                   // 보낼 데이터
            4,                      // DLC
            pdMS_TO_TICKS(1000)     // 송신 대기 시간
        );

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}