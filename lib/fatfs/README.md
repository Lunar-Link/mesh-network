# FatFs

ChaN's FatFs R0.12c (http://elm-chan.org/fsw/ff/), copied unchanged from STM32Cube L4
(`Middlewares/Third_Party/FatFs/src`): `ff.c`, `ff.h`, `diskio.h`, `integer.h`. `ffconf.h` is ST's
`ffconf_template.h` with the options set for the node's SD message log (see the note at its top). The disk
functions are in `src/sd_diskio.c`, on the SPI card driver in `src/sd.c`.

FatFs license (from the header of `ff.c`): redistributions of source code must retain the copyright notice,
this condition and the disclaimer. Copyright (C) 2017, ChaN, all right reserved.

Warnings are off for this library (`library.json`): it is third-party code built with the project's
`-Wall -Wextra -Wshadow`.
