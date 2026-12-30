# Сторонние компоненты и лицензии

[Лицензия MIT проекта](LICENSE) распространяется на собственный код и документацию BladeGTs.
У сторонних материалов сохраняются их лицензии и уведомления об авторских правах.
Ниже перечислены заимствования в исходниках и основные зависимости прошивки для ESP32-C6.
При распространении готового образа учитывайте также состав и условия конкретной сборки ESP-IDF.

## Материалы в репозитории

### esp-lampsmart-ble 1.0.3

[Компонент QB4-dev](https://github.com/QB4-dev/esp-lampsmart-ble/tree/93c601f898e96996250b66547a3c79762ce7e539)
предоставляет кодировщик команд и передачу по Bluetooth LE.
[Скрипт подготовки](scripts/prepare.sh) загружает закреплённую версию и применяет
[патч](scripts/lampsmart-pro.patch) к `src/lampsmart_ble.c` и `include/lampsmart_ble.h`.
Патч содержит фрагменты исходного кода компонента. В [декодере](scripts/decode_lamp.py)
использована таблица преобразования байтов V2 из `src/lampsmart_ble.c`.

В [манифесте компонента](https://github.com/QB4-dev/esp-lampsmart-ble/blob/93c601f898e96996250b66547a3c79762ce7e539/idf_component.yml)
указана лицензия MIT. В архиве этой версии нет отдельного файла лицензии или строки
об авторских правах в исходных файлах компонента. Условия MIT приведены ниже.

### ha-ble-adv

В [тестах декодера](tests/test_decode_lamp.py) использованы 12 примеров пакетов из
[тестов NicoIIT/ha-ble-adv](https://github.com/NicoIIT/ha-ble-adv/blob/aa900ec303760c15b0fa2b9b0ff83c4f16897a34/tests/codecs/test_fanlamp.py).
Для проверки полного BLE-пакета к примерам добавлены поля длины, типа и флагов.
[Реализация FanLamp](https://github.com/NicoIIT/ha-ble-adv/blob/aa900ec303760c15b0fa2b9b0ff83c4f16897a34/custom_components/ble_adv/codecs/fanlamp.py)
использовалась для сверки формата протокола.

[Лицензия MIT и уведомление автора](https://github.com/NicoIIT/ha-ble-adv/blob/aa900ec303760c15b0fa2b9b0ff83c4f16897a34/LICENSE)

```text
Copyright (c) 2019 - 2025  @NicoIIT
```

### Радиопротокол Xiaomi MJGJD01YL

При разработке [кодировщика пакетов](main/xiaomi_packet.c) и
[драйвера nRF24L01+](main/xiaomi_radio.c) использованы описания формата пакетов,
радиоканалов и синхронизации приёма в проектах
[lamperez/xiaomi-lightbar-nrf24](https://github.com/lamperez/xiaomi-lightbar-nrf24)
и [ebinf/lightbar2mqtt](https://github.com/ebinf/lightbar2mqtt).
В тестах используется синтетический идентификатор пульта.

## Компоненты прошивки

### ESP-IDF и esp-zigbee-lib

[ESP-IDF v5.5.2](https://github.com/espressif/esp-idf/tree/v5.5.2) и
[esp-zigbee-lib 1.6.9](https://github.com/espressif/esp-zigbee-sdk/tree/0d603d29148d0140e0ec564f6df62f84170d424f/components/esp-zigbee-lib)
распространяются по [Apache License 2.0](LICENSES/Apache-2.0.txt).
Тот же текст лицензии сопровождает библиотеки `esp_phy` и `esp_coex`.
В отдельных компонентах ESP-IDF действуют собственные условия.

- **ESP-IDF и esp-zigbee-lib.** Espressif Systems (Shanghai) CO LTD. В стеке Bluedroid также присутствует код Broadcom Corporation.
- **Mbed TLS 3.6.5.** Copyright The Mbed TLS Contributors. Для файлов с двойной лицензией
  `Apache-2.0 OR GPL-2.0-or-later` здесь используется Apache-2.0.

В поставку Bluetooth-контроллера ESP32-C6 входит следующее уведомление из
`components/bt/controller/lib_esp32c6/esp32c6-bt-lib/NOTICE`.

```text
Apache Mynewt NimBLE
Copyright 2015-2021 The Apache Software Foundation
Modifications Copyright 2017-2024 Espressif Systems (Shanghai) CO., LTD.

This product includes software developed at
The Apache Software Foundation (http://www.apache.org/).

Portions of this software were developed at
Runtime Inc, copyright 2015.
```

### FreeRTOS Kernel 10.5.1

В ESP-IDF используется модифицированное ядро FreeRTOS под лицензией MIT.
Уведомление из `components/freertos/FreeRTOS-Kernel/tasks.c` приведено ниже.

```text
Copyright (C) 2021 Amazon.com, Inc. or its affiliates.  All Rights Reserved.
SPDX-FileContributor: 2023-2025 Espressif Systems (Shanghai) CO LTD
```

### esp-zboss-lib 1.6.9

Для [библиотеки ZBOSS](https://github.com/espressif/esp-zboss-lib/tree/52b4ede6fcaf15f9521b102056f00c7300aa4404)
действуют отдельные условия, в том числе для распространения бинарных файлов.
Ниже приведён полный текст файла `LICENSE` из поставки компонента.

```text
/*
 * Copyright (c) 2012-2021 DSR Corporation, Denver CO, USA
 * Copyright (c) 2021 Espressif Systems (Shanghai) PTE LTD
 * All rights reserved.
 *
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form, except as embedded into a Espressif Systems
 *    integrated circuit in a product or a software update for such product,
 *    must reproduce the above copyright notice, this list of conditions and
 *    the following disclaimer in the documentation and/or other materials
 *    provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors
 *    may be used to endorse or promote products derived from this software without
 *    specific prior written permission.
 *
 * 4. Any software provided in binary form under this license must not be reverse
 *    engineered, decompiled, modified and/or disassembled.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
```

## Условия MIT для перечисленных выше материалов

К каждому компоненту под лицензией MIT применяются следующие условия вместе
с указанным для него уведомлением об авторских правах.

```text
MIT License

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Инструменты на компьютере

[Тест кодировщика](tests/test_encoder.py) использует системную библиотеку OpenSSL
(`libcrypto`). [Скрипт управления платой](lamp) запускает esptool и pySerial
из окружения сборки или локального каталога инструментов. Эти пакеты устанавливаются
отдельно и в исходный код проекта не включены.
