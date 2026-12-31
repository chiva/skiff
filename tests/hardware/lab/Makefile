# The lab's single-disc POPS DATA.PSP. Build inside build/ with the PSP toolchain.
PSPSDK := $(shell psp-config --pspsdk-path)
TARGET = loader
OBJS = loader.o pops.o exports.o
CFLAGS = -Os -G0 -Wall -Wextra -Werror
LIBS = -nostdlib -lpspmodinfo -lpspuser
include $(PSPSDK)/lib/build_prx.mak
