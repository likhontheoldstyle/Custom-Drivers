# RT-Dev — out-of-tree module for M2010J19CG (bengal), 4.19.157-perf-g1a6087bc0325-dirty
obj-m += rtdev.o

rtdev-objs := \
	src/rtdev_main.o \
	src/rtdev_entry.o \
	src/rtdev_mem.o \
	src/rtdev_proc.o \
	src/rtdev_stealth.o \
	src/rtdev_touch.o \
	src/rtdev_stub.o

ccflags-y += -I$(src)/src
ccflags-y += -Wno-unused-function -Wno-missing-prototypes
# clang 10 does not know -mno-outline-atomics for this target; guard it.
ccflags-y += $(call cc-option,-mno-outline-atomics,)

KBUILD_MODPOST_WARN := 1

.PHONY: clean
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
