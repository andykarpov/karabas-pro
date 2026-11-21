# Переходник Karabas-Pro (RP2040): PS/2, USB-Blaster, AVR ISP, UART

Плата втыкается двумя вилками mini-DIN в PS/2-разъёмы платы Karabas-Pro и берёт оттуда питание.
JTAG, ISP и UART подключаются шлейфами. Один USB-кабель к компьютеру даёт:

| Интерфейс USB | Что это | Чем пользоваться |
| --- | --- | --- |
| 0, vendor (USB-Blaster, 09FB:6001) | JTAG платы: FPGA и CPLD в одной цепочке (J2 платы) | Quartus: `jtagconfig`, `quartus_pgm` |
| CDC 0 «Karabas-Pro AVR UART» | UART AVR (J6 платы), скорость берётся из настроек порта, по умолчанию 115200 | терминал, `AT+KARABAS=` (`docs/AT_KARABAS.md`) |
| CDC 1 «Karabas-Pro AVR ISP» | ISP AVR (J5 платы), протокол STK500v1 | `avrdude -c stk500v1` |

Кроме того, USB-клавиатура и мышь (можно один приёмник на обе) в разъёме USB-A переходника
работают на плате как PS/2-клавиатура и PS/2-мышь. Логика PS/2 та же, что у переходника
`tools/usb-ps2-bridge` (на модулях и Raspberry Pi Pico), который остаётся как есть.

Схема: `pcb/karabas-pro-bridge/karabas-pro-bridge.kicad_sch`, это голые чипы: RP2040, flash,
кварц, LDO и SN74LV4T125. Схему строит `pcb/karabas-pro-bridge/gen_sch.py`, а
`check_nets.py` сверяет её цепи с выводами `src/board.h`. Плата ещё не разведена.

## Подключение к плате (rev.E)

| Переходник | Плата | Как |
| --- | --- | --- |
| J4 (вилка PS/2) | CON5 клавиатура | прямо в разъём; контакт 4 (5 В) питает переходник |
| J5 (вилка PS/2) | CON6 мышь | прямо в разъём; центры CON5 и CON6 в 15,494 мм |
| J6 2×5 | J2 «FPGA JTAG» | прямой 10-жильный шлейф, ключ к ключу |
| J7 2×3 | J5 «AVR JTAG» (на самом деле ISP) | прямой 6-жильный шлейф |
| J8 1×4 | J6 «AVR UART» | 4 провода, те же номера контактов (1 VCC не подключён) |

Переходник ничего не подаёт на выключенную плату:
- 5 В платы приходят только внутрь, через D2;
- U4 (выходы к плате, 5 В) питается от платы. За счёт Ioff без её 5 В его выходы в Z;
- JTAG включается, только когда на J6 контакт 4 есть 3,3 В платы (GP27);
- ISP и UART включаются, только когда есть 5 В платы (GP26, делитель 22k/33k).

Пока переходник не программирует, линии ISP (MOSI, SCK, RESET) и JTAG отпущены. Подтяжки на
~OE держат их отпущенными и во время сброса RP2040, поэтому связь AVR и FPGA на плате работает
так же, как без переходника.

## Quartus (USB-Blaster)

Переходник отвечает как USB-Blaster: VID/PID и EEPROM как у оригинала, протокол взят из
[pico-usb-blaster](https://github.com/thisiseth/pico-usb-blaster) (MIT). Работает только JTAG,
режимов AS и PS нет. Права на устройство в Linux (`/etc/udev/rules.d/51-usbblaster.rules`):

```
SUBSYSTEM=="usb", ATTR{idVendor}=="09fb", ATTR{idProduct}=="6001", MODE="0666"
```

В Docker-образе Quartus устройство нужно пробросить (jtagd работает внутри контейнера, на
loopback, так что `--network none` ему не мешает):

```sh
docker run --rm --network none -u "$(id -u):$(id -g)" --device /dev/bus/usb -v "$PWD:/work" -w /work \
  karabas-quartus:13.0sp1 sh -c 'jtagconfig && quartus_pgm -c USB-Blaster -m jtag -o "p;file.sof"'
```

Переходник составной (Blaster и два CDC). Если jtagd его не примет, есть запасной режим:
держать кнопку MODE при включении. Тогда переходник поднимается одним Blaster'ом, как
оригинал, без последовательных портов (PS/2 при этом работает).

## avrdude (AVR ISP)

```sh
avrdude -c stk500v1 -P /dev/serial/by-id/usb-Karabas_USB-Blaster_<serial>-if03 -b 115200 \
  -p m328p -U flash:w:firmware.hex:i -U lfuse:w:0xFF:m -U hfuse:w:0xD7:m
```

- Тип нужен именно `stk500v1` (или `avrisp`). Тип `arduino` пропускает стирание (`-e`) и шлёт
  адреса EEPROM в словах.
- SCK 1 МГц для AVR на 16 МГц (как на плате). Если AVR не отвечает (новый чип на 1 МГц с
  заводскими фьюзами), переходник сам переходит на 100 кГц.
- Пока идёт прошивка, AVR в сбросе, светит красный светодиод ISP.

## Прошивка переходника

```sh
cd tools/karabas-pro-bridge
cmake -S . -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico/pico-sdk \
  -DPICO_TOOLCHAIN_PATH=$HOME/.platformio/packages/toolchain-gccarmnoneeabi
ninja -C build          # build/karabas_pro_bridge.uf2
```

- Нужен pico-sdk 2.2.0 (без `PICO_SDK_PATH` CMake скачает его сам) и arm-none-eabi gcc с
  обычным newlib. gcc earlephilhower из PlatformIO не подходит: его newlib требует своих
  блокировок. Pico-PIO-USB 0.7.3 CMake скачивает сам.
- Загрузка: держать BOOT при включении и скопировать uf2 на диск `RPI-RP2`. Без кнопки:
  открыть и закрыть CDC 1 на 1200 бод (`stty -F /dev/ttyACMx 1200`), переходник уйдёт в
  BOOTSEL.
- Все выводы GP0..GP15 совпадают с Raspberry Pi Pico, так что для макета годится Pico с
  обвязкой по схеме. На GP26 обязательно нужен делитель 22k/33k от 5 В платы: без него
  прошивка считает плату выключенной и не трогает PS/2, UART и ISP.

| GP | Что | GP | Что |
| --- | --- | --- | --- |
| 0 | UART TX → AVR RX (U4) | 12 | ISP MOSI (U4) |
| 1 | UART RX ← AVR TX (U5) | 13 | ISP SCK (U4) |
| 2, 3 | USB-host D+ / D− | 14 | ISP MISO (U5) |
| 4, 5 | PS/2 клавиатура CLK / DATA (BSS138) | 15 | низкий: AVR в сбросе |
| 6, 7 | PS/2 мышь CLK / DATA (BSS138) | 16 | низкий: MOSI / SCK к плате |
| 8 | TCK | 18 | кнопка MODE |
| 9 | TMS | 19, 20 | светодиоды JTAG, ISP |
| 10 | TDI | 25 | светодиод USB-клавиатуры / мыши |
| 11 | TDO | 26, 27 | есть 5 В платы / 3,3 В JTAG |

## Проверки

- `test/isp_host/run.sh` (около 15 с): `isp.c` собирается для ПК, CDC 1 становится pty, а
  выводы ведут модель ATmega328P на уровне битов SPI. Настоящий avrdude стирает чип, пишет и
  сверяет 32 КБ flash, 1 КБ EEPROM и фьюзы, после чего дампы модели сравниваются с файлами.
  Шесть мутаций `isp.c` (последний коммит страницы, старший байт, маска страницы, адрес
  EEPROM, MISO, ~OE) стенд ловит.
- `pcb/karabas-pro-bridge/check_nets.py`: цепи схемы против `board.h`, через буферы до
  контактов разъёмов.

На железе не проверено (на 2026-11-21):
- примет ли jtagd из Quartus 13 составное устройство (иначе режим MODE);
- скорость и надёжность JTAG по шлейфу, `.jic` через SFL;
- ISP при подключённой к MISO TXB0104 на плате;
- PS/2 и USB-host: то же, что у `tools/usb-ps2-bridge` (тоже ещё не проверено).

## Детали (BOM)

| Что | Сколько | Корпус |
| --- | --- | --- |
| RP2040 | 1 | QFN-56 |
| W25Q16JVSS (или больше) | 1 | SOIC-8 5,3 мм |
| Кварц 12 МГц | 1 | 3225 |
| AP2112K-3.3 | 1 | SOT-23-5 |
| SN74LV4T125 | 2 | TSSOP-14 |
| BSS138 | 4 | SOT-23 |
| SS14 | 2 | SMA |
| Самовосстанавливающийся предохранитель 500 мА | 1 | 1206 |
| USB-C (HRO TYPE-C-31-M-12), USB-A | по 1 | |
| Вилка mini-DIN 6 (PS/2, «папа») | 2 | на плату; деталь ещё выбрать |
| IDC 2×5, IDC 2×3, PLS 1×4, PLS 1×3 (SWD) | по 1 | |
| Кнопки BOOT, RESET, MODE | 3 | |
| Светодиоды | 4 | 0603 |
| Резисторы, конденсаторы | ~40 | 0603 / 0805 |

Вместо SN74LV4T125 по цоколёвке подходят 74AHCT125 (U4) и 74LVC125 (U5), но у них нет Ioff:
от выключенной платы тогда нужно отключать переходник.
