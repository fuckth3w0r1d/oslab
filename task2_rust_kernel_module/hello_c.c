// SPDX-License-Identifier: GPL-2.0
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>

static int __init hello_c_init(void)
{
	pr_info("Hello from C!\n");
	return 0;
}

static void __exit hello_c_exit(void)
{
	pr_info("Bye from C!\n");
}

module_init(hello_c_init);
module_exit(hello_c_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("OS Course");
MODULE_DESCRIPTION("C reference kernel module for comparison");
