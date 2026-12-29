#!/bin/bash
# builds AnathemaTAS.kext (x86_64) against the SDK's Kernel.framework headers. The sizes and hashes of the firmware it takes
# come from the main repository's list (shared/fw_pins.py); the firmware itself is in neither. ANX_KEXTS: the folder of
# all our kexts inside the main repository, for a build from a copy of this one
set -e
cd "$(dirname "$0")"
K=${ANX_KEXTS:-..}
SDK=$(xcrun --sdk macosx --show-sdk-path); H=$SDK/System/Library/Frameworks/Kernel.framework/Headers
F="-arch x86_64 -mkernel -fno-builtin -nostdinc -I$H -I$K/AnathemaI2CHID/stub -I$K/AnathemaI2CHID -I$K/shared -DKERNEL -DKERNEL_PRIVATE -DAPPLE -DNeXT -mmacosx-version-min=12.0 -O2 -Wall"
X="-fapple-kext -std=gnu++17 -fno-rtti -fno-exceptions -Wno-unused-parameter -Wno-deprecated-declarations -Wno-inconsistent-missing-override"
python3 -I "$K/shared/fw_pins.py" fw_pins.c
clang++ $F $X -c AnathemaTAS.cpp -o d.o
clang++ $F $X -c "$K/shared/fw_file.cpp" -o f.o
clang $F -c "$K/shared/fw_check.c" -o c.o
clang $F -c fw_pins.c -o p.o
clang $F -c info.c -o i.o
clang $F -c kmod_glue.c -o k.o
clang++ -arch x86_64 -mmacosx-version-min=12.0 -nostdlib -Xlinker -kext -Xlinker -export_dynamic d.o f.o c.o p.o i.o k.o -o AnathemaTAS
rm -rf AnathemaTAS.kext && mkdir -p AnathemaTAS.kext/Contents/MacOS
cp Info.plist AnathemaTAS.kext/Contents/ && cp AnathemaTAS AnathemaTAS.kext/Contents/MacOS/
rm -f d.o f.o c.o p.o i.o k.o fw_pins.c AnathemaTAS
