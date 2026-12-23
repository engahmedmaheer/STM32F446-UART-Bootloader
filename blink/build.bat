@echo off
rem Builds blink.bin. Needs arm-none-eabi-gcc in PATH.
cd /d "%~dp0"
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -std=gnu99 -O2 -Wall -Wextra -ffreestanding -nostdlib -T blink.ld blink.c -o blink.elf || exit /b 1
arm-none-eabi-objcopy -O binary blink.elf blink.bin || exit /b 1
echo Built blink.bin
