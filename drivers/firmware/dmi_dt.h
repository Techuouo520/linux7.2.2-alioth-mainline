/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _DMI_DT_H
#define _DMI_DT_H

#include <linux/types.h>

#ifdef CONFIG_OF
int __init dmi_dt_build(u8 *ep_buf, size_t ep_size, u8 **table_out);
#else
static inline int __init dmi_dt_build(u8 *ep_buf, size_t ep_size,
				      u8 **table_out)
{
	return -ENODEV;
}
#endif

#endif
