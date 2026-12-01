# KR260에서 빌드: make / make clean
obj-m := logiccap.o
logiccap-y := logiccap_main.o logiccap_fops.o logiccap_buf.o logiccap_dma.o logiccap_hw.o

ccflags-y := -I$(src)/../include

KDIR ?= /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
