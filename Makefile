TARGET   = firmware

TOOLCHAIN = arm-none-eabi-
CC       = $(TOOLCHAIN)gcc
AS       = $(TOOLCHAIN)gcc
OBJCOPY  = $(TOOLCHAIN)objcopy
SIZE     = $(TOOLCHAIN)size

CPU      = -mcpu=cortex-m3 -mthumb

CFLAGS   = $(CPU) -O2 -Wall -Wextra -std=c11
CFLAGS  += -ffunction-sections -fdata-sections
CFLAGS  += -g

ASFLAGS  = $(CPU) -x assembler-with-cpp

LDFLAGS  = $(CPU) -T linker.ld -nostartfiles
LDFLAGS += -Wl,--gc-sections
LDFLAGS += -Wl,-Map=$(TARGET).map
LDFLAGS += -Wl,--start-group -lc -lgcc -Wl,--end-group

SRC_DIR  = src

# irqs.h ищет core_cm3.h через ../../CMSIS/Include/ от src/inc/
# Итого CMSIS должен лежать в корне: CMSIS/Include/core_cm3.h
CMSIS_DIR = CMSIS/Include

# --- Sources ---
# Рекурсивно ищем .c во всём src/, включая driver/ и external/
C_SRCS  := $(shell find $(SRC_DIR) -name '*.c')
AS_SRCS := start.s

# --- Include пути ---
# Все директории, где лежат .h или .c (h рядом с c) + CMSIS
INC_DIRS := $(sort \
    $(dir $(C_SRCS)) \
    $(dir $(shell find $(SRC_DIR) -name '*.h')) \
)
CFLAGS  += $(addprefix -I,$(INC_DIRS))
CFLAGS  += -I$(CMSIS_DIR)

# --- Objects и dependency files ---
OBJS := $(C_SRCS:.c=.o) $(AS_SRCS:.s=.o)
DEPS := $(C_SRCS:.c=.d)

# --- Готовые статические библиотеки в external/ ---
EXT_LIBS := $(wildcard $(SRC_DIR)/external/*.a)

# --- Правила ---
.PHONY: all clean size flash

all: $(TARGET).bin size

$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(EXT_LIBS)

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

%.o: %.s
	$(AS) $(ASFLAGS) -c $< -o $@

size: $(TARGET).elf
	$(SIZE) $<

# Прошивка через OpenOCD (настрой под свой адаптер)
flash: $(TARGET).bin
	openocd -f interface/cmsis-dap.cfg -f target/cortex_m.cfg \
	    -c "program $(TARGET).bin 0x00008000 verify reset exit"

-include $(DEPS)

clean:
	find . \( -name '*.o' -o -name '*.d' \) -delete
	rm -f $(TARGET).elf $(TARGET).bin $(TARGET).map
