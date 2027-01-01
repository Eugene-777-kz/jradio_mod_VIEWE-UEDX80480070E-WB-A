# _VIEWE-UEDX80480070E-WB-A (7", 800x480)

Сборка: ESP-IDF 5.5.x. Перед первой сборкой удалить старые build/ и sdkconfig.

- idf.py -p COMx erase-flash
- idf.py -p COMx flash
- idf.py -p COMx littlefs-flash

## Пины
RGB и тайминги: `components/board/include/display/viewe_uedx80480070.h`.
Остальное: `board_options.h` (подсветка 2, тач 19/20, I2S 17/44/18, SD 10/11/12/13).

## Если что-то не так
- Картинка вверх ногами: `TFT_MIRROR_X` и `TFT_MIRROR_Y` = 0 в заголовке дисплея.
- Касания зеркальны: `TOUCH_MIRROR_X` / `TOUCH_MIRROR_Y` в `board_options.h`.
- Мерцание: `DISPLAY_PIXEL_CLOCK_HZ` 14000000 или 16000000.
- Полосы или дрожание на краях пикселей: `RGB_PCLK_ACTIVE_NEG` = 0.

## Чего нет на этой плате
USB-флешка (19/20 заняты тачем), WS2812 (GPIO1 занят дисплеем), энкодер и кнопки.
Обновления по сети из исходного проекта для этого экрана не выходят.
