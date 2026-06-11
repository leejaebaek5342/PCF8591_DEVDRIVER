# PCF8591 I2C ADC Character Device Driver

Raspberry Pi에서 동작하는 PCF8591(8-bit ADC/DAC) I2C 디바이스 드라이버입니다.
Linux 커널 모듈로 작성되었으며, character device(`/dev/pcf8591`)를 통해
유저 공간에서 ADC 값을 읽을 수 있습니다.

## 특징

- I2C 서브시스템 기반 드라이버 (`struct i2c_driver`)
- Device Tree 매칭 방식 (`compatible = "jambaek,pcf8591"`)
- Character device 인터페이스 (`open` / `read` / `write` / `release`)
- 채널 0~3 단일 변환(single-ended) 모드 ADC 읽기
- 채널 선택 직후 dummy read 처리 (PCF8591 변환 지연 특성 대응)

## 개발 환경

- **빌드 호스트**: Ubuntu (UTM 가상머신, arm64)
- **타겟 보드**: Raspberry Pi (arm64), 직접 빌드한 Linux 6.12.x 커널 (Raspberry Pi 커널 트리)
- **커널 소스**: 빌드 호스트의 `/usr/src/linux` — 타겟에서 실행 중인 커널과 동일한 소스/설정
- **센서**: PCF8591 모듈 — I2C 버스 1, 주소 `0x48`

> 모듈은 타겟 보드에서 실행 중인 커널과 **동일한 소스/설정으로 빌드한 커널 트리**를
> 대상으로 빌드해야 합니다. 버전이나 심볼 CRC가 다르면 로드 시
> `disagrees about version of symbol` 에러가 발생합니다.

## 하드웨어 연결

| PCF8591 | Raspberry Pi |
|---------|--------------|
| VCC     | 3.3V (Pin 1) |
| GND     | GND (Pin 6)  |
| SDA     | GPIO2 / SDA1 (Pin 3) |
| SCL     | GPIO3 / SCL1 (Pin 5) |

연결 확인 (Raspberry Pi에서):

```bash
sudo i2cdetect -y 1
# 0x48 위치에 장치가 보여야 함
```

## 빌드 (Ubuntu에서 크로스 컴파일)

```bash
make
```

Makefile은 arm64 크로스 컴파일을 기본으로 사용합니다:

```makefile
obj-m := pcf8591_drv.o
KDIR := /usr/src/linux

default:
	$(MAKE) ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -C $(KDIR) M=$(shell pwd) modules
clean:
	$(MAKE) ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -C $(KDIR) M=$(shell pwd) clean
```

빌드 결과물: `pcf8591_drv.ko`

## Device Tree Overlay 등록

드라이버는 Device Tree 매칭으로 probe됩니다.
overlay를 컴파일해서 Raspberry Pi에 적용합니다.

```bash
# overlay 컴파일
dtc -@ -I dts -O dtb -o pcf8591.dtbo pcf8591-overlay.dts
```

Raspberry Pi에서:

```bash
sudo cp pcf8591.dtbo /boot/firmware/overlays/
echo "dtoverlay=pcf8591" | sudo tee -a /boot/firmware/config.txt
sudo reboot
```

## 타겟 보드로 전송 및 로드

```bash
# Ubuntu에서 전송
scp pcf8591_drv.ko jambaek@raspberrypi:/home/jambaek/
```

Raspberry Pi에서:

```bash
# 모듈 로드
sudo insmod pcf8591_drv.ko

# 로드 확인
dmesg | grep pcf8591
# pcf8591 probe addr=0x48
# created /dev/pcf8591 major=XXX minor=0
# pcf8591 driver loaded

# 모듈 제거
sudo rmmod pcf8591_drv
```

## 사용법

### 쉘에서 직접 사용

```bash
# 채널 선택 (0 ~ 3)
echo 2 | sudo tee /dev/pcf8591

# 선택한 채널의 ADC 값 읽기 (0 ~ 255)
sudo cat /dev/pcf8591
# CH2=143
```

### 테스트 앱 사용

```bash
# 빌드 (Raspberry Pi에서)
gcc pcf8591_app.c -o pcf8591_app

# 실행: 채널 번호를 인자로 전달
sudo ./pcf8591_app 2
# ADC read: CH2=143
```

## 인터페이스 설계

| 동작 | 의미 |
|------|------|
| `write("0"~"3")` | 읽을 ADC 채널 선택 |
| `read()` | 현재 선택된 채널의 변환 값을 `CHn=value` 형식으로 반환 |

쉘에서 `echo`와 `cat`만으로 동작을 검증할 수 있도록
별도 유저 프로그램 없이 사용 가능한 텍스트 인터페이스로 설계했습니다.

## 한계점

현재 버전은 학습 및 기본 동작 검증을 목적으로 설계하였으며, 다음과 같은 한계가 있습니다.

1. **전역 상태 기반 채널 선택**
   채널 선택이 디바이스 전역 상태(`current_channel`)로 관리됩니다.
   여러 프로세스가 동시에 디바이스를 열면, 한쪽의 채널 변경이
   다른 쪽 read 결과에 영향을 주는 race condition이 존재합니다.

2. **동기화 부재**
   read/write 경로에 mutex 등의 락이 없어,
   동시 접근 시 I2C 트랜잭션 순서가 보장되지 않습니다.

3. **ADC 전용**
   PCF8591의 DAC(아날로그 출력) 기능은 지원하지 않습니다.
   현재 write가 채널 선택에 사용되고 있어, DAC 지원 시
   인터페이스 재설계(ioctl 도입)가 필요합니다.

4. **멀티채널 일괄 읽기 미지원**
   채널 4개를 모두 읽으려면 write/read를 4회 반복해야 하며,
   채널 간 측정 시점 차이가 발생합니다.
   (PCF8591의 auto-increment 모드 미사용)

## 파일 구성

```
.
├── pcf8591_drv.c          # 드라이버 소스
├── pcf8591_app.c          # 유저 공간 테스트 앱
├── Makefile               # 커널 모듈 빌드 (arm64 크로스 컴파일)
├── pcf8591-overlay.dts    # Device Tree overlay
└── README.md
```

## License

GPL-2.0