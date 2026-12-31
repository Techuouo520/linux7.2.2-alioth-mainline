// SPDX-License-Identifier: GPL-2.0-only

#define pr_fmt(fmt) "DMI: " fmt

#include <linux/ctype.h>
#include <linux/dmi.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/of.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/unaligned.h>

#include "dmi_dt.h"

#define DMI_DT_TABLE_MAX	1024
#define DMI_DT_STR_MAX		64

// Qualcomm DT ddr_device_type encoding from ABL
#define QCOM_DDR_TYPE_LPDDR1	2
#define QCOM_DDR_TYPE_LPDDR2	3
#define QCOM_DDR_TYPE_LPDDR3	4
#define QCOM_DDR_TYPE_LPDDR4	5
#define QCOM_DDR_TYPE_LPDDR4X	7
#define QCOM_DDR_TYPE_LPDDR5	8

// SMBIOS 3.3 Type 17 memory type and form factor codes
#define SMBIOS_MEM_TYPE_UNKNOWN	0x02
#define SMBIOS_MEM_TYPE_LPDDR	0x1B
#define SMBIOS_MEM_TYPE_LPDDR2	0x1C
#define SMBIOS_MEM_TYPE_LPDDR3	0x1D
#define SMBIOS_MEM_TYPE_LPDDR4	0x1E
#define SMBIOS_MEM_TYPE_LPDDR5	0x23
#define SMBIOS_FORM_ROW_CHIPS	0x0B

struct dmi_dt_builder {
	u8 *buf;
	size_t cap;
	size_t len;
	bool overflow;
};

static u8 dmi_dt_table[DMI_DT_TABLE_MAX];

static void __init smbios_write_zero(struct dmi_dt_builder *b, size_t n)
{
	if (b->overflow || b->len + n > b->cap) {
		b->overflow = true;
		return;
	}
	memset(b->buf + b->len, 0, n);
	b->len += n;
}

static u8 __init smbios_add_str(struct dmi_dt_builder *b, u8 *str_idx,
				const char *s)
{
	size_t slen;

	if (!s || !s[0])
		return 0;

	slen = strlen(s) + 1;
	if (b->overflow || b->len + slen > b->cap) {
		b->overflow = true;
		return 0;
	}

	memcpy(b->buf + b->len, s, slen);
	b->len += slen;
	(*str_idx)++;
	return *str_idx;
}

static void __init smbios_finish_strings(struct dmi_dt_builder *b, u8 str_idx)
{
	if (str_idx == 0)
		smbios_write_zero(b, 2);
	else
		smbios_write_zero(b, 1);
}

static u8 * __init smbios_begin_rec(struct dmi_dt_builder *b, u8 type, u8 len,
				    u16 handle)
{
	u8 *rec;

	if (b->overflow || b->len + len > b->cap) {
		b->overflow = true;
		return NULL;
	}

	rec = b->buf + b->len;
	memset(rec, 0, len);
	rec[0] = type;
	rec[1] = len;
	put_unaligned_le16(handle, rec + 2);
	b->len += len;
	return rec;
}

static void __init dmi_dt_extract_arg(const char *bootargs, const char *key,
				      char *out, size_t out_sz)
{
	size_t klen = strlen(key);
	const char *p = bootargs;
	size_t n = 0;

	out[0] = '\0';
	if (!p)
		return;

	while (*p) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!strncmp(p, key, klen)) {
			p += klen;
			while (*p && *p != ' ' && *p != '\t' && n + 1 < out_sz)
				out[n++] = *p++;
			out[n] = '\0';
			return;
		}
		while (*p && *p != ' ' && *p != '\t')
			p++;
	}
}

static u8 __init dmi_dt_chassis_type(const char *chassis)
{
	if (!chassis)
		return 0x02;
	if (!strcmp(chassis, "handset"))
		return 0x0B;
	if (!strcmp(chassis, "tablet"))
		return 0x1E;
	if (!strcmp(chassis, "laptop"))
		return 0x09;
	if (!strcmp(chassis, "desktop"))
		return 0x03;
	return 0x02;
}

static u8 __init dmi_dt_mem_type(u32 ddr_type)
{
	switch (ddr_type) {
	case QCOM_DDR_TYPE_LPDDR1:
		return SMBIOS_MEM_TYPE_LPDDR;
	case QCOM_DDR_TYPE_LPDDR2:
		return SMBIOS_MEM_TYPE_LPDDR2;
	case QCOM_DDR_TYPE_LPDDR3:
		return SMBIOS_MEM_TYPE_LPDDR3;
	case QCOM_DDR_TYPE_LPDDR4:
	case QCOM_DDR_TYPE_LPDDR4X:
		return SMBIOS_MEM_TYPE_LPDDR4;
	case QCOM_DDR_TYPE_LPDDR5:
		return SMBIOS_MEM_TYPE_LPDDR5;
	default:
		return SMBIOS_MEM_TYPE_UNKNOWN;
	}
}

static u32 __init dmi_dt_read_bwmon_speed_mts(u32 ddr_type)
{
	struct device_node *bwmon, *opp_tbl, *opp;
	u32 max_mts = 0;

	bwmon = of_find_compatible_node(NULL, NULL, "qcom,sc7280-llcc-bwmon");
	if (!bwmon)
		bwmon = of_find_compatible_node(NULL, NULL,
						"qcom,sm8250-llcc-bwmon");
	if (!bwmon)
		return 0;

	opp_tbl = of_parse_phandle(bwmon, "operating-points-v2", 0);
	of_node_put(bwmon);
	if (!opp_tbl)
		return 0;

	for_each_child_of_node(opp_tbl, opp) {
		u32 peak32 = 0;
		u64 peak64 = 0;
		u32 mts;

		if (!of_property_read_u32(opp, "opp-peak-kBps", &peak32))
			peak64 = peak32;
		else if (of_property_read_u64(opp, "opp-peak-kBps", &peak64))
			continue;

		// opp-peak-kBps = freq_mhz * 4 bytes * 1000; DDR MT/s = freq_mhz * 2
		mts = div_u64(peak64, 2000);
		if (ddr_type && ddr_type != QCOM_DDR_TYPE_LPDDR5 && mts > 4266)
			continue;
		if (mts > max_mts)
			max_mts = mts;
	}

	of_node_put(opp_tbl);
	return max_mts;
}

static void __init dmi_dt_read_memory(u32 *total_mib_out, u32 *ddr_type_out,
				      u32 *speed_mts_out)
{
	struct device_node *np = NULL;
	u64 total_bytes = 0;
	u32 ddr_type = 0;
	u32 speed_mts = 0;
	u32 total_mib, rem;

	for_each_node_by_type(np, "memory") {
		int na = of_n_addr_cells(np);
		int ns = of_n_size_cells(np);
		int len = 0;
		const __be32 *reg;

		if (!ddr_type)
			of_property_read_u32(np, "ddr_device_type", &ddr_type);
		if (!speed_mts)
			of_property_read_u32(np, "ddr-speed-mts", &speed_mts);

		reg = of_get_property(np, "reg", &len);
		if (!reg || na <= 0 || ns <= 0)
			continue;

		len /= sizeof(__be32);
		while (len >= na + ns) {
			total_bytes += of_read_number(reg + na, ns);
			reg += na + ns;
			len -= na + ns;
		}
	}

	total_mib = total_bytes >> 20;
	rem = total_mib % 1024;
	// Account for SoC firmware carveout holes omitted from DT /memory/reg
	if (rem && (1024 - rem) <= 256)
		total_mib += 1024 - rem;

	if (!speed_mts)
		speed_mts = dmi_dt_read_bwmon_speed_mts(ddr_type);

	*total_mib_out = total_mib;
	*ddr_type_out = ddr_type;
	*speed_mts_out = speed_mts;
}

static void __init dmi_dt_parse_compat(struct device_node *root, char *vendor,
				       size_t vendor_sz, char *board,
				       size_t board_sz, char *soc,
				       size_t soc_sz)
{
	const char *compat0 = NULL;
	const char *compat1 = NULL;
	const char *comma;

	vendor[0] = '\0';
	board[0] = '\0';
	soc[0] = '\0';

	of_property_read_string_index(root, "compatible", 0, &compat0);
	of_property_read_string_index(root, "compatible", 1, &compat1);

	if (compat0) {
		comma = strchr(compat0, ',');
		if (comma) {
			size_t vlen = min_t(size_t, comma - compat0,
					    vendor_sz - 1);
			memcpy(vendor, compat0, vlen);
			vendor[vlen] = '\0';
			if (vendor[0])
				vendor[0] = toupper(vendor[0]);
			strscpy(board, comma + 1, board_sz);
		} else {
			strscpy(board, compat0, board_sz);
		}
	}

	if (compat1)
		strscpy(soc, compat1, soc_sz);
}

int __init dmi_dt_build(u8 *ep_buf, size_t ep_size, u8 **table_out)
{
	struct device_node *root, *chosen;
	struct dmi_dt_builder b = {
		.buf = dmi_dt_table,
		.cap = sizeof(dmi_dt_table),
	};
	const char *model = NULL;
	const char *chassis = NULL;
	const char *bootargs = NULL;
	const char *bios_vendor = "Devicetree";
	const char *bios_ver = "DT";
	char vendor[DMI_DT_STR_MAX];
	char board[DMI_DT_STR_MAX];
	char soc[DMI_DT_STR_MAX];
	char hwver[DMI_DT_STR_MAX];
	char serial[DMI_DT_STR_MAX];
	char sku[DMI_DT_STR_MAX];
	u32 total_mib = 0;
	u32 ddr_type = 0;
	u32 speed_mts = 0;
	u8 *rec;
	u8 sidx;
	u8 csum = 0;
	int i;

	if (!of_have_populated_dt() || ep_size < 24)
		return -ENODEV;

	root = of_find_node_by_path("/");
	if (!root)
		return -ENODEV;

	of_property_read_string(root, "model", &model);
	of_property_read_string(root, "chassis-type", &chassis);
	dmi_dt_parse_compat(root, vendor, sizeof(vendor), board, sizeof(board),
			    soc, sizeof(soc));
	of_node_put(root);

	if (!strncmp(soc, "qcom,", 5)) {
		bios_vendor = "Qualcomm";
		bios_ver = "ABL";
	}

	hwver[0] = '\0';
	serial[0] = '\0';
	sku[0] = '\0';
	chosen = of_find_node_by_path("/chosen");
	if (chosen) {
		of_property_read_string(chosen, "bootargs", &bootargs);
		dmi_dt_extract_arg(bootargs, "androidboot.hwversion=", hwver,
				   sizeof(hwver));
		dmi_dt_extract_arg(bootargs, "androidboot.serialno=", serial,
				   sizeof(serial));
		dmi_dt_extract_arg(bootargs, "androidboot.cert=", sku,
				   sizeof(sku));
		of_node_put(chosen);
	}

	dmi_dt_read_memory(&total_mib, &ddr_type, &speed_mts);
	if (!model && !total_mib)
		return -ENODEV;

	// Type 0: BIOS Information
	rec = smbios_begin_rec(&b, DMI_ENTRY_BIOS, 0x18, 0x0000);
	if (rec) {
		sidx = 0;
		rec[0x04] = smbios_add_str(&b, &sidx, bios_vendor);
		rec[0x05] = smbios_add_str(&b, &sidx, bios_ver);
		smbios_finish_strings(&b, sidx);
	}

	// Type 1: System Information
	rec = smbios_begin_rec(&b, DMI_ENTRY_SYSTEM, 0x1B, 0x0001);
	if (rec) {
		sidx = 0;
		rec[0x04] = smbios_add_str(&b, &sidx, vendor);
		rec[0x05] = smbios_add_str(&b, &sidx, model ? model : board);
		rec[0x06] = smbios_add_str(&b, &sidx, hwver);
		rec[0x07] = smbios_add_str(&b, &sidx, serial);
		rec[0x19] = smbios_add_str(&b, &sidx, sku);
		rec[0x1A] = smbios_add_str(&b, &sidx, soc);
		smbios_finish_strings(&b, sidx);
	}

	// Type 2: Baseboard Information
	rec = smbios_begin_rec(&b, DMI_ENTRY_BASEBOARD, 0x0F, 0x0002);
	if (rec) {
		sidx = 0;
		rec[0x04] = smbios_add_str(&b, &sidx, vendor);
		rec[0x05] = smbios_add_str(&b, &sidx, board);
		rec[0x06] = smbios_add_str(&b, &sidx, soc);
		smbios_finish_strings(&b, sidx);
	}

	// Type 3: System Enclosure
	rec = smbios_begin_rec(&b, DMI_ENTRY_CHASSIS, 0x15, 0x0003);
	if (rec) {
		sidx = 0;
		rec[0x04] = smbios_add_str(&b, &sidx, vendor);
		rec[0x05] = dmi_dt_chassis_type(chassis);
		smbios_finish_strings(&b, sidx);
	}

	if (total_mib > 0) {
		u64 total_bytes = (u64)total_mib << 20;

		// Type 16: Physical Memory Array
		rec = smbios_begin_rec(&b, DMI_ENTRY_PHYS_MEM_ARRAY, 0x17, 0x0010);
		if (rec) {
			rec[0x04] = 0x03;
			rec[0x05] = 0x03;
			rec[0x06] = 0x03;
			if (total_mib < (2U << 20)) {
				put_unaligned_le32(total_mib << 10, rec + 0x07);
			} else {
				put_unaligned_le32(0x80000000U, rec + 0x07);
				put_unaligned_le64(total_bytes, rec + 0x0F);
			}
			put_unaligned_le16(0xFFFE, rec + 0x0B);
			put_unaligned_le16(1, rec + 0x0D);
			smbios_finish_strings(&b, 0);
		}

		// Type 17: Memory Device (SMBIOS 3.3, 84 bytes)
		rec = smbios_begin_rec(&b, DMI_ENTRY_MEM_DEVICE, 0x54, 0x0011);
		if (rec) {
			sidx = 0;
			put_unaligned_le16(0x0010, rec + 0x04);
			put_unaligned_le16(0xFFFE, rec + 0x06);
			put_unaligned_le16(0xFFFF, rec + 0x08);
			put_unaligned_le16(0xFFFF, rec + 0x0A);
			if (total_mib < 0x7FFF) {
				put_unaligned_le16((u16)total_mib, rec + 0x0C);
			} else {
				put_unaligned_le16(0x7FFF, rec + 0x0C);
				put_unaligned_le32(total_mib, rec + 0x1C);
			}
			rec[0x0E] = SMBIOS_FORM_ROW_CHIPS;
			rec[0x10] = smbios_add_str(&b, &sidx, "SoC On-Board");
			rec[0x11] = smbios_add_str(&b, &sidx, "DRAM");
			rec[0x12] = dmi_dt_mem_type(ddr_type);
			put_unaligned_le16(0x0080, rec + 0x13);
			if (speed_mts && speed_mts < 0xFFFF) {
				put_unaligned_le16((u16)speed_mts, rec + 0x15);
				put_unaligned_le16((u16)speed_mts, rec + 0x20);
			}
			rec[0x28] = 0x03;
			put_unaligned_le16(0x0008, rec + 0x29);
			put_unaligned_le64(total_bytes, rec + 0x3C);
			smbios_finish_strings(&b, sidx);
		}
	}

	// Type 127: End-of-Table
	rec = smbios_begin_rec(&b, DMI_ENTRY_END_OF_TABLE, 0x04, 0x007F);
	if (rec)
		smbios_finish_strings(&b, 0);

	if (b.overflow || b.len == 0)
		return -ENOSPC;

	// Build SMBIOS 3.3.0 64-bit entry point (_SM3_)
	memset(ep_buf, 0, ep_size);
	memcpy(ep_buf, "_SM3_", 5);
	ep_buf[6] = 24;
	ep_buf[7] = 3;
	ep_buf[8] = 3;
	ep_buf[9] = 0;
	ep_buf[10] = 1;
	put_unaligned_le32((u32)b.len, ep_buf + 12);
	for (i = 0; i < 24; i++)
		csum += ep_buf[i];
	ep_buf[5] = (u8)(-csum);

	*table_out = dmi_dt_table;
	return 0;
}
