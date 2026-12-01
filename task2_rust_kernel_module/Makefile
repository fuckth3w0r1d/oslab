KDIR ?= /lib/modules/$(shell uname -r)/build
RUST_LIB_DIR ?= /usr/src/linux-lib-rust-$(shell uname -r)/rust
RUSTC ?= rustc-1.91

obj-m += rust_hello.o

all:
	$(MAKE) -C $(KDIR) M=$(PWD) RUSTC=$(RUSTC) KRUSTFLAGS="-L $(RUST_LIB_DIR)/" modules

c:
	$(MAKE) -C $(KDIR) M=$(PWD) obj-m=hello_c.o modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f hello_c.ko hello_c.mod hello_c.mod.c hello_c.mod.o hello_c.o .hello_c.*.cmd
