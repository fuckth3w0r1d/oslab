KDIR ?= /lib/modules/$(shell uname -r)/build
RUSTC ?= rustc-1.91

obj-m += rust_hello.o

all:
	$(MAKE) -C $(KDIR) M=$(PWD) RUSTC=$(RUSTC) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
