# rkmppw: wrapper do driver MPP (VPU) da Rockchip para kernel atual.
#
#   make KDIR=/arvore/do/kernel ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
#
# vendor/ e o drivers/video/rockchip/mpp do Rockchip develop-6.1, intocado
# (vendor/ORIGEM.txt), mais os headers que ele usa (vendor/include).
# Toda adaptacao fica em compat/ e patches/.
KDIR ?= /lib/modules/$(shell uname -r)/build
ARCH ?= arm
CROSS_COMPILE ?= arm-linux-gnueabihf-
BUILD := $(CURDIR)/build

all: modules

$(BUILD)/.stamp: $(shell find vendor compat patches -type f 2>/dev/null) Kbuild
	rm -rf $(BUILD)
	cp -a vendor $(BUILD)
	cp -a compat $(BUILD)/compat
	cp Kbuild $(BUILD)/Kbuild
	rm -f $(BUILD)/Makefile $(BUILD)/Kconfig
	set -e; for p in $$(ls patches/*.patch 2>/dev/null | sort); do \
		echo "patch $$p"; patch -s -p1 -d $(BUILD) < $$p; done
	touch $@

modules: $(BUILD)/.stamp
	$(MAKE) -C $(KDIR) M=$(BUILD) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) modules
	$(CROSS_COMPILE)strip --strip-debug -o $(BUILD)/rkmppw-s.ko $(BUILD)/rkmppw.ko

clean:
	rm -rf $(BUILD)

.PHONY: all modules clean
