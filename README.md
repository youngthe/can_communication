# ESP32 TWAI/CAN 통신 코드 문서화

## 1. 코드 목적

이 코드는 ESP32의 **TWAI 드라이버**를 사용하여 CAN 통신을 수행하는 예제입니다.

주요 기능은 다음과 같습니다.

1. ESP32 CAN TX/RX 핀 설정
2. TWAI 드라이버 초기화
3. CAN 메시지 송신
4. CAN 메시지 수신
5. Bus-Off 상태 감지 및 복구
6. 주기적으로 CAN 명령 송신

현재 설정은 다음과 같습니다.

| 항목 | 설정값 |
|---|---|
| CAN TX 핀 | GPIO 22 |
| CAN RX 핀 | GPIO 21 |
| CAN 속도 | 125 kbps |
| CAN 모드 | Normal Mode |
| 수신 필터 | 모든 메시지 수신 |
| 송신 프레임 | Extended 29-bit |
| 송신 주기 | 1초 간격 |
| 송신 데이터 길이 | 4 bytes |

---

## 2. 전체 동작 흐름

```text
app_main()
 ├─ can_init()
 │   ├─ TWAI 설정 생성
 │   ├─ 드라이버 설치
 │   └─ TWAI 시작
 │
 ├─ can_receive_task 생성
 │   └─ CAN 메시지 지속 수신
 │
 └─ while(1)
     ├─ CAN 데이터 00 00 27 10 송신
     ├─ 1초 대기
     ├─ CAN 데이터 00 00 00 00 송신
     └─ 1초 대기
```

---

## 3. 주요 매크로

```c
#define TAG "TWAI_EXAMPLE"

#define CAN_TX_GPIO GPIO_NUM_22
#define CAN_RX_GPIO GPIO_NUM_21

#define TX_CAN_ID   0x801
```

### 설명

| 매크로 | 의미 |
|---|---|
| `TAG` | ESP_LOG 출력 시 사용되는 로그 태그 |
| `CAN_TX_GPIO` | ESP32의 CAN TX 핀 |
| `CAN_RX_GPIO` | ESP32의 CAN RX 핀 |
| `TX_CAN_ID` | 송신 CAN ID로 정의되어 있지만, 현재 코드에서는 실제 송신에 사용되지 않음 |

주의할 점은 `TX_CAN_ID`는 `0x801`로 정의되어 있지만, 실제 `app_main()`에서는 `can_send_message(0x0001, ...)`로 직접 ID를 넣고 있습니다.

즉, 현재 `TX_CAN_ID` 매크로는 사용되지 않습니다.

---

## 4. `can_recovery_check()`

```c
static void can_recovery_check(void)
```

### 역할

TWAI 드라이버 상태를 확인하고, Bus-Off 또는 Stopped 상태일 경우 복구를 시도합니다.

### 주요 처리 흐름

```text
TWAI 상태 확인
 ├─ BUS_OFF 상태인가?
 │   └─ twai_initiate_recovery() 호출
 │
 ├─ RECOVERING 상태인가?
 │   ├─ 최대 100회, 10ms 간격으로 상태 확인
 │   └─ STOPPED 상태가 되면 twai_start() 호출
 │
 └─ STOPPED 상태인가?
     └─ twai_start() 호출
```

### Bus-Off 상태란?

CAN 통신 중 송신 에러가 계속 누적되면 CAN 컨트롤러가 버스에 더 이상 영향을 주지 않기 위해 **Bus-Off 상태**로 들어갑니다.

이 함수는 그런 상태를 감지하고 다시 통신 가능한 상태로 복구하는 역할을 합니다.

### 핵심 코드

```c
if (status.state == TWAI_STATE_BUS_OFF) {
    ESP_LOGE(TAG, "CAN BUS-OFF detected. Start recovery...");

    esp_err_t ret = twai_initiate_recovery();
}
```

Bus-Off 상태가 감지되면 `twai_initiate_recovery()`를 호출합니다.

```c
if (status.state == TWAI_STATE_RECOVERING) {
    while (retry < 100) {
        twai_get_status_info(&status);

        if (status.state == TWAI_STATE_STOPPED) {
            twai_start();
            return;
        }

        vTaskDelay(pdMS_TO_TICKS(10));
        retry++;
    }
}
```

복구가 진행 중이면 최대 1초 동안 복구 완료를 기다립니다.

---

## 5. `can_init()`

```c
static void can_init(void)
```

### 역할

TWAI 드라이버를 설정하고 시작합니다.

### 주요 설정

```c
twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
    CAN_TX_GPIO,
    CAN_RX_GPIO,
    TWAI_MODE_NORMAL
);
```

ESP32의 CAN TX/RX 핀과 CAN 동작 모드를 설정합니다.

```c
g_config.tx_queue_len = 10;
g_config.rx_queue_len = 10;
```

송신 큐와 수신 큐 크기를 각각 10개로 설정합니다.

```c
twai_timing_config_t t_config = TWAI_TIMING_CONFIG_125KBITS();
```

CAN 통신 속도를 125 kbps로 설정합니다.

만약 PCAN 또는 VESC가 500 kbps로 설정되어 있다면 아래처럼 변경해야 합니다.

```c
twai_timing_config_t t_config = TWAI_TIMING_CONFIG_500KBITS();
```

```c
twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
```

모든 CAN 메시지를 수신하도록 필터를 설정합니다.

---

## 6. `can_send_message()`

```c
static esp_err_t can_send_message(uint32_t can_id,
                                  bool is_extended,
                                  const uint8_t *data,
                                  uint8_t dlc,
                                  TickType_t timeout_ticks)
```

### 역할

CAN 메시지를 송신하는 공통 함수입니다.

### 매개변수 설명

| 매개변수 | 설명 |
|---|---|
| `can_id` | 송신할 CAN ID |
| `is_extended` | Extended 29-bit ID 사용 여부 |
| `data` | 송신할 데이터 배열 |
| `dlc` | 데이터 길이, 최대 8 byte |
| `timeout_ticks` | 송신 큐에 메시지를 넣기 위해 기다릴 최대 시간 |

### 처리 흐름

```text
DLC 검사
 ├─ dlc > 8이면 에러 반환
 │
TWAI 상태 확인
 ├─ RUNNING 상태가 아니면 복구 시도 후 에러 반환
 │
CAN 메시지 구조체 생성
 ├─ ID 설정
 ├─ Standard / Extended 설정
 ├─ RTR 비활성화
 ├─ DLC 설정
 └─ 데이터 복사
 │
twai_transmit() 호출
 ├─ 성공 시 송신 로그 출력
 └─ 실패 시 복구 함수 호출
```

### DLC 검사

```c
if (dlc > 8) {
    ESP_LOGE(TAG, "Invalid DLC: %d", dlc);
    return ESP_ERR_INVALID_ARG;
}
```

Classic CAN 데이터 프레임은 최대 8 byte까지 송신할 수 있기 때문에 `dlc > 8`이면 에러 처리합니다.

### TWAI 상태 검사

```c
twai_get_status_info(&status);

if (status.state != TWAI_STATE_RUNNING) {
    ESP_LOGW(TAG, "TWAI is not running. State:%d", status.state);

    can_recovery_check();

    return ESP_ERR_INVALID_STATE;
}
```

송신 전 TWAI 상태가 `RUNNING`인지 확인합니다.

`RUNNING` 상태가 아니면 송신하지 않고 복구를 시도합니다.

### CAN 메시지 생성

```c
twai_message_t tx_msg = {0};

tx_msg.identifier = can_id;
tx_msg.extd = is_extended ? 1 : 0;
tx_msg.rtr = 0;
tx_msg.data_length_code = dlc;
```

| 필드 | 의미 |
|---|---|
| `identifier` | CAN ID |
| `extd` | Extended ID 여부 |
| `rtr` | Remote Frame 여부 |
| `data_length_code` | 데이터 길이 |

현재 코드는 `rtr = 0`이므로 일반 데이터 프레임입니다.

### 데이터 복사

```c
if (data != NULL && dlc > 0) {
    memcpy(tx_msg.data, data, dlc);
}
```

송신할 데이터가 있으면 CAN 메시지 구조체에 복사합니다.

### 송신

```c
esp_err_t ret = twai_transmit(&tx_msg, timeout_ticks);
```

`twai_transmit()`는 CAN 버스에 바로 전송한다기보다는, 송신 큐에 메시지를 넣고 TWAI 컨트롤러가 실제 버스 상황에 따라 전송하도록 요청하는 함수입니다.

---

## 7. `can_receive_task()`

```c
static void can_receive_task(void *arg)
```

### 역할

CAN 메시지를 계속 수신하는 FreeRTOS 태스크입니다.

### 처리 흐름

```text
while(1)
 ├─ twai_receive()로 최대 1초 대기
 ├─ 수신 성공
 │   ├─ CAN 수신 로그 출력
 │   ├─ RTR 프레임이 아니면 데이터 출력
 │   └─ data[2], data[3] 출력
 │
 ├─ 타임아웃
 │   └─ CAN receive timeout 출력
 │
 └─ 기타 에러
     └─ 에러 로그 출력
```

### 수신 대기

```c
esp_err_t ret = twai_receive(&rx_msg, pdMS_TO_TICKS(1000));
```

최대 1초 동안 CAN 메시지를 기다립니다.

1초 안에 메시지가 들어오지 않으면 `ESP_ERR_TIMEOUT`이 반환됩니다.

### 데이터 출력

```c
if (!rx_msg.rtr) {
    printf("Data: ");
    for (int i = 0; i < rx_msg.data_length_code; i++) {
        printf("%02X ", rx_msg.data[i]);
    }
    printf("\n");
}
```

Remote Frame이 아닌 일반 Data Frame일 때만 데이터를 출력합니다.

### 주의할 점

```c
printf("%02X %02X", rx_msg.data[2], rx_msg.data[3]);
```

이 코드는 수신 데이터 길이가 최소 4바이트 이상이라고 가정합니다.

하지만 실제 수신 메시지의 `data_length_code`가 2 이하라면 `rx_msg.data[2]`, `rx_msg.data[3]` 접근은 의미 없는 값을 출력할 수 있습니다.

더 안전하게 작성하려면 다음처럼 수정하는 것이 좋습니다.

```c
if (rx_msg.data_length_code >= 4) {
    printf("%02X %02X\n", rx_msg.data[2], rx_msg.data[3]);
}
```

---

## 8. `app_main()`

```c
void app_main(void)
```

### 역할

프로그램의 시작점입니다.

### 처리 흐름

```c
can_init();

xTaskCreate(can_receive_task, "can_receive_task", 4096, NULL, 5, NULL);
```

먼저 CAN 드라이버를 초기화하고, 수신 태스크를 생성합니다.

이후 무한 루프에서 CAN 메시지를 주기적으로 송신합니다.

---

## 9. 송신 데이터 분석

### 첫 번째 송신

```c
uint8_t data[4] = {
    0x00,
    0x00,
    0x27,
    0x10
};
```

송신 데이터는 다음과 같습니다.

```text
00 00 27 10
```

`0x2710`은 10진수로 `10000`입니다.

VESC 기준으로 duty 명령이라면 보통 `10000 = 100%`와 같은 스케일로 해석될 가능성이 있습니다.

### 두 번째 송신

```c
data[2] = 0x00;
data[3] = 0x00;
```

송신 데이터는 다음과 같이 변경됩니다.

```text
00 00 00 00
```

즉, 첫 번째 명령으로 값을 주고, 1초 뒤에 0으로 정지 명령을 보내는 구조입니다.

---

## 10. 현재 코드에서 주의할 점

### 10.1 `TX_CAN_ID`가 사용되지 않음

```c
#define TX_CAN_ID   0x801
```

하지만 실제 송신은 다음처럼 하고 있습니다.

```c
can_send_message(0x0001, true, data, 4, pdMS_TO_TICKS(1000));
```

둘 중 하나로 통일하는 것이 좋습니다.

예:

```c
can_send_message(TX_CAN_ID, true, data, 4, pdMS_TO_TICKS(1000));
```

---

### 10.2 Extended ID 사용 여부 확인 필요

현재 송신은 Extended Frame입니다.

```c
true // Extended 29-bit
```

하지만 CAN ID는 `0x0001`입니다.

```c
can_send_message(0x0001, true, data, 4, ...);
```

VESC CAN 명령을 보내려는 목적이라면 단순히 `0x0001`이 아니라, 명령 번호와 VESC ID를 조합한 Extended ID를 사용해야 할 수 있습니다.

예를 들어 VESC에서 자주 쓰는 형태는 다음과 같습니다.

```c
CAN ID = (COMMAND << 8) | VESC_ID
```

즉, duty 명령이 `0`이고 VESC ID가 `1`이면:

```c
CAN ID = (0 << 8) | 1 = 0x000001
```

RPM 명령이나 전류 명령이면 ID가 달라집니다.

---

### 10.3 수신 데이터 길이 검사 필요

현재는 무조건 `rx_msg.data[2]`, `rx_msg.data[3]`를 출력합니다.

```c
printf("%02X %02X", rx_msg.data[2], rx_msg.data[3]);
```

안전하게 하려면 다음처럼 수정하는 것이 좋습니다.

```c
if (rx_msg.data_length_code >= 4) {
    printf("%02X %02X\n", rx_msg.data[2], rx_msg.data[3]);
}
```

---

### 10.4 수신 태스크에서 Bus-Off 복구가 없음

송신 실패 시에는 `can_recovery_check()`를 호출하지만, 수신 쪽에서 에러가 발생했을 때는 복구를 호출하지 않습니다.

```c
else {
    ESP_LOGE(TAG, "twai_receive failed: %s", esp_err_to_name(ret));
}
```

필요하면 아래처럼 추가할 수 있습니다.

```c
else {
    ESP_LOGE(TAG, "twai_receive failed: %s", esp_err_to_name(ret));
    can_recovery_check();
}
```

---

## 11. 추천 개선 코드: 수신부

수신부는 다음처럼 안전하게 바꾸는 것을 추천합니다.

```c
static void can_receive_task(void *arg)
{
    twai_message_t rx_msg;

    while (1) {
        esp_err_t ret = twai_receive(&rx_msg, pdMS_TO_TICKS(1000));

        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "CAN Message Received");

            ESP_LOGI(TAG,
                     "ID: 0x%08lX, Type: %s, DLC: %d, RTR: %d",
                     rx_msg.identifier,
                     rx_msg.extd ? "Extended" : "Standard",
                     rx_msg.data_length_code,
                     rx_msg.rtr);

            if (!rx_msg.rtr) {
                printf("Data: ");

                for (int i = 0; i < rx_msg.data_length_code; i++) {
                    printf("%02X ", rx_msg.data[i]);
                }

                printf("\n");

                if (rx_msg.data_length_code >= 4) {
                    printf("Data[2:3]: %02X %02X\n",
                           rx_msg.data[2],
                           rx_msg.data[3]);
                }
            }
        }
        else if (ret == ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "CAN receive timeout");
        }
        else {
            ESP_LOGE(TAG, "twai_receive failed: %s", esp_err_to_name(ret));
            can_recovery_check();
        }
    }
}
```

---

## 12. 요약

이 코드는 ESP32에서 TWAI 드라이버를 사용해 CAN 통신을 수행하는 기본 구조입니다.

핵심 구성은 다음과 같습니다.

```text
can_init()
    CAN 드라이버 초기화

can_send_message()
    CAN 메시지 송신

can_receive_task()
    CAN 메시지 수신

can_recovery_check()
    Bus-Off 또는 Stopped 상태 복구

app_main()
    초기화 후 수신 태스크 실행, 주기적 송신
```

현재 코드에서 가장 먼저 정리하면 좋은 부분은 다음 3가지입니다.

1. `TX_CAN_ID`와 실제 송신 ID를 통일하기
2. 수신 데이터 길이 검사 후 `data[2]`, `data[3]` 접근하기
3. VESC 명령 목적이라면 CAN ID 조합 방식이 맞는지 확인하기

---

## 13. 개선 체크리스트

- [ ] `TX_CAN_ID`를 실제 송신 ID와 통일한다.
- [ ] CAN 속도 125 kbps / 500 kbps 중 실제 장비 설정과 일치시키다.
- [ ] 수신 데이터 길이 검사 후 배열에 접근한다.
- [ ] 송신 실패뿐 아니라 수신 에러 상황에서도 복구 함수를 호출한다.
- [ ] VESC 사용 시 `COMMAND << 8 | VESC_ID` 구조가 맞는지 확인한다.
- [ ] CAN_H, CAN_L 종단저항 상태를 확인한다.
- [ ] ESP32, CAN 트랜시버, 외부 장비의 GND 공통 연결을 확인한다.
