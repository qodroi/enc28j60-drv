#Makefile

TARGET := enc28j60_drv

obj-m := $(TARGET).o
$(TARGET)-objs := enc28j60.o enc28j60_spi.o
ccflags-y += -I$(src)/include -Werror -Wall -O2 -c -D__KERNEL__ \
				-Wno-error=unused-function -Wno-error=comment -DMODULE -DDEBUG

-include Makefile.local
PI ?= rpi

all:
	$(MAKE) -C /lib/modules/$$(uname -r)/build M=$(CURDIR) modules
clean:
	$(MAKE) -C /lib/modules/$$(uname -r)/build M=$(CURDIR) clean

sync:
	rsync -avz --exclude '.git' --exclude '*.o' --exclude '*.ko' --exclude '.*.cmd' ./ $(PI):~/
