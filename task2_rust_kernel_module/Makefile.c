KDIR ?= /lib/modules/$(shell uname -r)/build
obj-m += hello_c.o

all:
	$(MAKE) -C $(KDIR) M=$(PWD) -f $(PWD)/Makefile.c modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) -f $(PWD)/Makefile.c clean
