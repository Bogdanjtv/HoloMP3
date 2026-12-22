set -e
P=$DEVKITPRO/portlibs/switch
A="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE"
aarch64-none-elf-g++ main.cpp -o app.elf -O2 $A -D__SWITCH__ -I$DEVKITPRO/libnx/include \
  $($P/bin/aarch64-none-elf-pkg-config --cflags libmpg123 SDL2_ttf sdl2) \
  -specs=$DEVKITPRO/libnx/switch.specs -L$DEVKITPRO/libnx/lib \
  $($P/bin/aarch64-none-elf-pkg-config --static --libs libmpg123 SDL2_ttf sdl2) -lnx
$DEVKITPRO/tools/bin/nacptool --create "HoloMP3" "Bogdanjtv" "1.0" app.nacp
$DEVKITPRO/tools/bin/elf2nro app.elf holomp3.nro --nacp=app.nacp --icon=icon.jpg
