// SPDX-License-Identifier: GPL-2.0-only
// Awinic AW8697 / AW8695 LRA haptic driver

#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#define AW8697_REG_ID			0x00
#define AW8697_CHIPID			0x97
#define AW8695_CHIPID			0x95
#define AW8697_SOFTRST_VAL		0xaa

#define AW8697_REG_SYSINT		0x02
#define AW8697_SYSINT_BSTERRI		BIT(7)
#define AW8697_SYSINT_OVI		BIT(6)
#define AW8697_SYSINT_UVLI		BIT(5)
#define AW8697_SYSINT_OCDI		BIT(2)
#define AW8697_SYSINT_OTI		BIT(1)
#define AW8697_SYSINT_DONEI		BIT(0)

#define AW8697_REG_SYSINTM		0x03
#define AW8697_SYSINTM_BSTERR_OFF	BIT(7)
#define AW8697_SYSINTM_UVLO_MASK	BIT(5)
#define AW8697_SYSINTM_UVLO_OFF		BIT(5)
#define AW8697_SYSINTM_FF_AE_OFF	BIT(4)
#define AW8697_SYSINTM_FF_AF_OFF	BIT(3)
#define AW8697_SYSINTM_DONE_OFF		BIT(0)

#define AW8697_REG_SYSCTRL		0x04
#define AW8697_SYSCTRL_WAVDAT_MASK	GENMASK(7, 6)
#define AW8697_SYSCTRL_WAVDAT_2X	0
#define AW8697_SYSCTRL_RAMINIT_MASK	BIT(5)
#define AW8697_SYSCTRL_PLAY_MODE_MASK	GENMASK(3, 2)
#define AW8697_SYSCTRL_PLAY_MODE_RAM	0
#define AW8697_SYSCTRL_BST_MODE_MASK	BIT(1)
#define AW8697_SYSCTRL_BST_BYPASS	0
#define AW8697_SYSCTRL_WORK_MODE_MASK	BIT(0)
#define AW8697_SYSCTRL_ACTIVE		0
#define AW8697_SYSCTRL_STANDBY		1

#define AW8697_REG_GO			0x05
#define AW8697_GO_ENABLE		BIT(0)
#define AW8697_GO_DISABLE		0

#define AW8697_REG_WAVSEQ1		0x07
#define AW8697_REG_WAVSEQ2		0x08
#define AW8697_WAVSEQ_MASK		GENMASK(6, 0)

#define AW8697_REG_WAVLOOP1		0x0f
#define AW8697_WAVLOOP1_SEQ1_MASK	GENMASK(7, 4)
#define AW8697_WAVLOOP_INFINITE		0x0f

#define AW8697_REG_DBGCTRL		0x20
#define AW8697_DBGCTRL_INT_MODE_MASK	BIT(2)
#define AW8697_DBGCTRL_INT_MODE_EDGE	1

#define AW8697_REG_BASE_ADDRH		0x21
#define AW8697_REG_BASE_ADDRL		0x22
#define AW8697_REG_FIFO_AEH		0x23
#define AW8697_REG_FIFO_AEL		0x24
#define AW8697_REG_FIFO_AFH		0x25
#define AW8697_REG_FIFO_AFL		0x26

#define AW8697_REG_PWMPRC		0x2d
#define AW8697_PWMPRC_PRC_MASK		BIT(7)

#define AW8697_REG_PWMDBG		0x2e
#define AW8697_PWMDBG_PWM_MODE_MASK	GENMASK(6, 5)
#define AW8697_PWMDBG_PWM_24K		2

#define AW8697_REG_BSTDBG1		0x31
#define AW8697_REG_BSTDBG2		0x32
#define AW8697_REG_BSTDBG3		0x33
#define AW8697_REG_BSTCFG		0x34
#define AW8697_BSTCFG_PEAKCUR_MASK	GENMASK(2, 0)
#define AW8697_BSTCFG_PEAKCUR_3P5A	5

#define AW8697_REG_ANADBG		0x35
#define AW8697_ANADBG_IOC_MASK		GENMASK(3, 2)
#define AW8697_ANADBG_IOC_4P65A		3

#define AW8697_REG_DATDBG		0x39
#define AW8697_REG_BSTDBG4		0x3a
#define AW8697_BSTDBG4_BSTVOL_MASK	GENMASK(5, 1)
#define AW8697_BSTVOL_DEFAULT		0x11

#define AW8697_REG_PRLVL		0x3e
#define AW8697_PRLVL_PR_MASK		BIT(7)

#define AW8697_REG_RAMADDRH		0x40
#define AW8697_REG_RAMADDRL		0x41
#define AW8697_REG_RAMDATA		0x42
#define AW8697_REG_GLB_STATE		0x46
#define AW8697_GLB_STATE_MASK		GENMASK(3, 0)
#define AW8697_GLB_STATE_STANDBY	0

#define AW8697_REG_BST_AUTO		0x47
#define AW8697_BST_AUTO_AUTOSW_MASK	BIT(2)
#define AW8697_BST_AUTO_RAM_MASK	BIT(0)

#define AW8697_REG_TSET			0x4d
#define AW8697_REG_R_SPARE		0x5d

#define AW8697_REG_DETCTRL		0x5f
#define AW8697_DETCTRL_PROTECT_MASK	BIT(5)
#define AW8697_DETCTRL_DIAG_GO_MASK	BIT(0)

#define AW8697_REG_ADCTEST		0x66
#define AW8697_ADCTEST_VBAT_MODE_MASK	BIT(6)

#define AW8697_RAM_BASE_ADDR		0x0800
#define AW8697_MAX_GAIN			0x80

struct aw8697_sram_header {
	u8 version;
	__be16 start_address;
	__be16 end_address;
} __packed;

struct aw8697_data {
	struct device *dev;
	struct i2c_client *client;
	struct regmap *regmap;
	struct gpio_desc *reset_gpio;
	struct input_dev *input_dev;
	struct work_struct play_work;
	u16 level;
};

static const struct regmap_config aw8697_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.cache_type = REGCACHE_NONE,
	.max_register = 0x7f,
};

// One 170 Hz sine cycle at 24 kHz sample rate (24000 / 141 = 170.2 Hz)
static const u8 aw8697_waveform[] = {
	0x00, 0x04, 0x07, 0x0b, 0x0f, 0x13, 0x16, 0x1a, 0x1d, 0x21, 0x24, 0x28,
	0x2b, 0x2e, 0x31, 0x34, 0x37, 0x3a, 0x3c, 0x3f, 0x41, 0x44, 0x46, 0x48,
	0x4a, 0x4b, 0x4d, 0x4e, 0x50, 0x51, 0x52, 0x52, 0x53, 0x54, 0x54, 0x54,
	0x54, 0x54, 0x53, 0x53, 0x52, 0x51, 0x50, 0x4f, 0x4e, 0x4c, 0x4b, 0x49,
	0x47, 0x45, 0x42, 0x40, 0x3e, 0x3b, 0x38, 0x36, 0x33, 0x30, 0x2c, 0x29,
	0x26, 0x23, 0x1f, 0x1c, 0x18, 0x14, 0x11, 0x0d, 0x09, 0x06, 0x02, 0xfe,
	0xfa, 0xf7, 0xf3, 0xef, 0xec, 0xe8, 0xe4, 0xe1, 0xdd, 0xda, 0xd7, 0xd4,
	0xd0, 0xcd, 0xca, 0xc8, 0xc5, 0xc2, 0xc0, 0xbe, 0xbb, 0xb9, 0xb7, 0xb5,
	0xb4, 0xb2, 0xb1, 0xb0, 0xaf, 0xae, 0xad, 0xad, 0xac, 0xac, 0xac, 0xac,
	0xac, 0xad, 0xae, 0xae, 0xaf, 0xb0, 0xb2, 0xb3, 0xb5, 0xb6, 0xb8, 0xba,
	0xbc, 0xbf, 0xc1, 0xc4, 0xc6, 0xc9, 0xcc, 0xcf, 0xd2, 0xd5, 0xd8, 0xdc,
	0xdf, 0xe3, 0xe6, 0xea, 0xed, 0xf1, 0xf5, 0xf9, 0xfc,
};

static const struct aw8697_sram_header aw8697_sram_hdr = {
	.version = 0x01,
	.start_address = cpu_to_be16(AW8697_RAM_BASE_ADDR +
				     sizeof(struct aw8697_sram_header)),
	.end_address = cpu_to_be16(AW8697_RAM_BASE_ADDR +
				   sizeof(struct aw8697_sram_header) +
				   ARRAY_SIZE(aw8697_waveform) - 1),
};

static int aw8697_wait_standby(struct aw8697_data *haptics)
{
	unsigned int val;
	int err;

	err = regmap_read_poll_timeout(haptics->regmap, AW8697_REG_GLB_STATE,
				       val,
				       FIELD_GET(AW8697_GLB_STATE_MASK, val) ==
				       AW8697_GLB_STATE_STANDBY,
				       2000, 200000);
	if (err)
		dev_err(haptics->dev, "did not enter standby: %d\n", err);

	return err;
}

static int aw8697_set_standby(struct aw8697_data *haptics)
{
	int err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_SYSINTM,
				 AW8697_SYSINTM_UVLO_MASK,
				 AW8697_SYSINTM_UVLO_OFF);
	if (err)
		return err;

	return regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
				  AW8697_SYSCTRL_WORK_MODE_MASK,
				  FIELD_PREP(AW8697_SYSCTRL_WORK_MODE_MASK,
					     AW8697_SYSCTRL_STANDBY));
}

static int aw8697_set_active(struct aw8697_data *haptics)
{
	unsigned int int_val;
	int err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
				 AW8697_SYSCTRL_WORK_MODE_MASK,
				 FIELD_PREP(AW8697_SYSCTRL_WORK_MODE_MASK,
					    AW8697_SYSCTRL_ACTIVE));
	if (err)
		return err;

	// Clear pending status before enabling UVLO interrupt
	err = regmap_read(haptics->regmap, AW8697_REG_SYSINT, &int_val);
	if (err)
		return err;

	return regmap_update_bits(haptics->regmap, AW8697_REG_SYSINTM,
				  AW8697_SYSINTM_UVLO_MASK, 0);
}

static int aw8697_stop(struct aw8697_data *haptics)
{
	int err;

	err = regmap_write(haptics->regmap, AW8697_REG_GO, AW8697_GO_DISABLE);
	if (err)
		return err;

	aw8697_wait_standby(haptics);

	return aw8697_set_standby(haptics);
}

static int aw8697_play_sine(struct aw8697_data *haptics)
{
	u8 gain;
	int err;

	err = aw8697_stop(haptics);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
				 AW8697_SYSCTRL_PLAY_MODE_MASK |
				 AW8697_SYSCTRL_BST_MODE_MASK,
				 FIELD_PREP(AW8697_SYSCTRL_PLAY_MODE_MASK,
					    AW8697_SYSCTRL_PLAY_MODE_RAM) |
				 FIELD_PREP(AW8697_SYSCTRL_BST_MODE_MASK,
					    AW8697_SYSCTRL_BST_BYPASS));
	if (err)
		return err;

	err = aw8697_set_active(haptics);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_BST_AUTO,
				 AW8697_BST_AUTO_AUTOSW_MASK |
				 AW8697_BST_AUTO_RAM_MASK,
				 AW8697_BST_AUTO_AUTOSW_MASK |
				 AW8697_BST_AUTO_RAM_MASK);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_WAVSEQ1,
				 AW8697_WAVSEQ_MASK,
				 FIELD_PREP(AW8697_WAVSEQ_MASK, 1));
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_WAVSEQ2,
				 AW8697_WAVSEQ_MASK,
				 FIELD_PREP(AW8697_WAVSEQ_MASK, 0));
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_WAVLOOP1,
				 AW8697_WAVLOOP1_SEQ1_MASK,
				 FIELD_PREP(AW8697_WAVLOOP1_SEQ1_MASK,
					    AW8697_WAVLOOP_INFINITE));
	if (err)
		return err;

	gain = (u32)haptics->level * AW8697_MAX_GAIN / 0xffff;
	if (!gain)
		gain = 1;

	err = regmap_write(haptics->regmap, AW8697_REG_DATDBG, gain);
	if (err)
		return err;

	return regmap_write(haptics->regmap, AW8697_REG_GO, AW8697_GO_ENABLE);
}

static void aw8697_play_work(struct work_struct *work)
{
	struct aw8697_data *haptics =
		container_of(work, struct aw8697_data, play_work);
	int err;

	if (haptics->level)
		err = aw8697_play_sine(haptics);
	else
		err = aw8697_stop(haptics);

	if (err)
		dev_err(haptics->dev, "haptic playback update failed: %d\n", err);
}

static int aw8697_haptics_play(struct input_dev *dev, void *data,
			       struct ff_effect *effect)
{
	struct aw8697_data *haptics = input_get_drvdata(dev);
	u16 level;

	level = effect->u.rumble.strong_magnitude;
	if (!level)
		level = effect->u.rumble.weak_magnitude;

	if (haptics->level == level)
		return 0;

	haptics->level = level;
	schedule_work(&haptics->play_work);

	return 0;
}

static void aw8697_close(struct input_dev *input)
{
	struct aw8697_data *haptics = input_get_drvdata(input);
	int err;

	cancel_work_sync(&haptics->play_work);
	haptics->level = 0;

	err = aw8697_stop(haptics);
	if (err)
		dev_err(haptics->dev, "failed to stop on close: %d\n", err);
}

static void aw8697_hw_reset(struct aw8697_data *haptics)
{
	gpiod_set_value_cansleep(haptics->reset_gpio, 1);
	usleep_range(5000, 5500);
	gpiod_set_value_cansleep(haptics->reset_gpio, 0);
	usleep_range(5000, 5500);
}

static int aw8697_offset_calibration(struct aw8697_data *haptics)
{
	unsigned int val;
	int err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
				 AW8697_SYSCTRL_RAMINIT_MASK,
				 AW8697_SYSCTRL_RAMINIT_MASK);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_DETCTRL,
				 AW8697_DETCTRL_DIAG_GO_MASK,
				 AW8697_DETCTRL_DIAG_GO_MASK);
	if (err)
		goto out_raminit;

	err = regmap_read_poll_timeout(haptics->regmap, AW8697_REG_DETCTRL,
				       val, !(val & AW8697_DETCTRL_DIAG_GO_MASK),
				       1000, 50000);
	if (err)
		dev_warn(haptics->dev, "offset calibration timed out: %d\n", err);

out_raminit:
	regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
			   AW8697_SYSCTRL_RAMINIT_MASK, 0);
	return err;
}

static int aw8697_haptic_init(struct aw8697_data *haptics)
{
	int err;

	err = aw8697_set_standby(haptics);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
				 AW8697_SYSCTRL_WAVDAT_MASK,
				 FIELD_PREP(AW8697_SYSCTRL_WAVDAT_MASK,
					    AW8697_SYSCTRL_WAVDAT_2X));
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_PWMDBG,
				 AW8697_PWMDBG_PWM_MODE_MASK,
				 FIELD_PREP(AW8697_PWMDBG_PWM_MODE_MASK,
					    AW8697_PWMDBG_PWM_24K));
	if (err)
		return err;

	// Disable motor over-current protection clamp per vendor defaults
	err = regmap_update_bits(haptics->regmap, AW8697_REG_DETCTRL,
				 AW8697_DETCTRL_PROTECT_MASK,
				 AW8697_DETCTRL_PROTECT_MASK);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_PWMPRC,
				 AW8697_PWMPRC_PRC_MASK, 0);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_PRLVL,
				 AW8697_PRLVL_PR_MASK, 0);
	if (err)
		return err;

	// Enable hardware VBAT compensation
	err = regmap_update_bits(haptics->regmap, AW8697_REG_ADCTEST,
				 AW8697_ADCTEST_VBAT_MODE_MASK,
				 AW8697_ADCTEST_VBAT_MODE_MASK);
	if (err)
		return err;

	err = aw8697_offset_calibration(haptics);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_BSTDBG1, 0x30);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_BSTDBG2, 0xeb);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_BSTDBG3, 0xd4);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_TSET, 0x12);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_R_SPARE, 0x68);
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_ANADBG,
				 AW8697_ANADBG_IOC_MASK,
				 FIELD_PREP(AW8697_ANADBG_IOC_MASK,
					    AW8697_ANADBG_IOC_4P65A));
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_BSTCFG,
				 AW8697_BSTCFG_PEAKCUR_MASK,
				 FIELD_PREP(AW8697_BSTCFG_PEAKCUR_MASK,
					    AW8697_BSTCFG_PEAKCUR_3P5A));
	if (err)
		return err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_BSTDBG4,
				 AW8697_BSTDBG4_BSTVOL_MASK,
				 FIELD_PREP(AW8697_BSTDBG4_BSTVOL_MASK,
					    AW8697_BSTVOL_DEFAULT));
	if (err)
		return err;

	return regmap_update_bits(haptics->regmap, AW8697_REG_BST_AUTO,
				  AW8697_BST_AUTO_AUTOSW_MASK |
				  AW8697_BST_AUTO_RAM_MASK, 0);
}

static int aw8697_ram_init(struct aw8697_data *haptics)
{
	u16 base = AW8697_RAM_BASE_ADDR;
	int err;

	err = regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
				 AW8697_SYSCTRL_RAMINIT_MASK,
				 AW8697_SYSCTRL_RAMINIT_MASK);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_BASE_ADDRH, base >> 8);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_BASE_ADDRL, base & 0xff);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_FIFO_AEH, (base >> 2) >> 8);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_FIFO_AEL, (base >> 2) & 0xff);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_FIFO_AFH,
			   (base - (base >> 2)) >> 8);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_FIFO_AFL,
			   (base - (base >> 2)) & 0xff);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_RAMADDRH, base >> 8);
	if (err)
		goto out_raminit;

	err = regmap_write(haptics->regmap, AW8697_REG_RAMADDRL, base & 0xff);
	if (err)
		goto out_raminit;

	err = regmap_noinc_write(haptics->regmap, AW8697_REG_RAMDATA,
				 &aw8697_sram_hdr, sizeof(aw8697_sram_hdr));
	if (err)
		goto out_raminit;

	err = regmap_noinc_write(haptics->regmap, AW8697_REG_RAMDATA,
				 aw8697_waveform, ARRAY_SIZE(aw8697_waveform));

out_raminit:
	regmap_update_bits(haptics->regmap, AW8697_REG_SYSCTRL,
			   AW8697_SYSCTRL_RAMINIT_MASK, 0);
	return err;
}

static irqreturn_t aw8697_irq(int irq, void *data)
{
	struct aw8697_data *haptics = data;
	unsigned int val;
	int err;

	err = regmap_read(haptics->regmap, AW8697_REG_SYSINT, &val);
	if (err) {
		dev_err(haptics->dev, "failed to read SYSINT: %d\n", err);
		return IRQ_NONE;
	}

	if (val & AW8697_SYSINT_BSTERRI)
		dev_err(haptics->dev, "boost short circuit fault\n");
	if (val & AW8697_SYSINT_OVI)
		dev_err(haptics->dev, "over-voltage fault\n");
	if (val & AW8697_SYSINT_UVLI)
		dev_err(haptics->dev, "under-voltage lockout fault\n");
	if (val & AW8697_SYSINT_OCDI)
		dev_err(haptics->dev, "over-current fault\n");
	if (val & AW8697_SYSINT_OTI)
		dev_err(haptics->dev, "over-temperature fault\n");
	if (val & AW8697_SYSINT_DONEI)
		dev_dbg(haptics->dev, "playback done\n");

	return IRQ_HANDLED;
}

static int aw8697_detect(struct aw8697_data *haptics)
{
	unsigned int chip_id;
	int err;

	err = regmap_read(haptics->regmap, AW8697_REG_ID, &chip_id);
	if (err)
		return dev_err_probe(haptics->dev, err,
				     "failed to read chip ID\n");

	if (chip_id != AW8697_CHIPID && chip_id != AW8695_CHIPID) {
		dev_err(haptics->dev, "unexpected chip ID: 0x%02x\n", chip_id);
		return -ENODEV;
	}

	dev_info(haptics->dev, "detected Awinic AW86%02x haptic driver\n", chip_id);
	return 0;
}

static int aw8697_probe(struct i2c_client *client)
{
	struct aw8697_data *haptics;
	unsigned int int_val;
	int err;

	haptics = devm_kzalloc(&client->dev, sizeof(*haptics), GFP_KERNEL);
	if (!haptics)
		return -ENOMEM;

	haptics->dev = &client->dev;
	haptics->client = client;
	i2c_set_clientdata(client, haptics);

	haptics->regmap = devm_regmap_init_i2c(client, &aw8697_regmap_config);
	if (IS_ERR(haptics->regmap))
		return dev_err_probe(haptics->dev, PTR_ERR(haptics->regmap),
				     "failed to initialize regmap\n");

	haptics->reset_gpio = devm_gpiod_get(haptics->dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(haptics->reset_gpio))
		return dev_err_probe(haptics->dev, PTR_ERR(haptics->reset_gpio),
				     "failed to get reset gpio\n");

	aw8697_hw_reset(haptics);

	err = aw8697_detect(haptics);
	if (err)
		return err;

	err = regmap_write(haptics->regmap, AW8697_REG_ID, AW8697_SOFTRST_VAL);
	if (err)
		return dev_err_probe(haptics->dev, err, "software reset failed\n");

	usleep_range(3000, 3500);

	err = regmap_read(haptics->regmap, AW8697_REG_SYSINT, &int_val);
	if (err)
		return dev_err_probe(haptics->dev, err, "failed to clear interrupts\n");

	err = regmap_update_bits(haptics->regmap, AW8697_REG_DBGCTRL,
				 AW8697_DBGCTRL_INT_MODE_MASK,
				 FIELD_PREP(AW8697_DBGCTRL_INT_MODE_MASK,
					    AW8697_DBGCTRL_INT_MODE_EDGE));
	if (err)
		return dev_err_probe(haptics->dev, err,
				     "failed to configure interrupt mode\n");

	err = regmap_write(haptics->regmap, AW8697_REG_SYSINTM,
			   AW8697_SYSINTM_BSTERR_OFF |
			   AW8697_SYSINTM_UVLO_OFF |
			   AW8697_SYSINTM_FF_AE_OFF |
			   AW8697_SYSINTM_FF_AF_OFF |
			   AW8697_SYSINTM_DONE_OFF);
	if (err)
		return dev_err_probe(haptics->dev, err,
				     "failed to configure interrupt masks\n");

	if (client->irq > 0) {
		err = devm_request_threaded_irq(haptics->dev, client->irq,
						NULL, aw8697_irq, IRQF_ONESHOT,
						"aw8697", haptics);
		if (err)
			return dev_err_probe(haptics->dev, err,
					     "failed to request irq\n");
	}

	INIT_WORK(&haptics->play_work, aw8697_play_work);

	err = aw8697_haptic_init(haptics);
	if (err)
		return dev_err_probe(haptics->dev, err, "haptic init failed\n");

	err = aw8697_ram_init(haptics);
	if (err)
		return dev_err_probe(haptics->dev, err, "SRAM init failed\n");

	haptics->input_dev = devm_input_allocate_device(haptics->dev);
	if (!haptics->input_dev)
		return -ENOMEM;

	haptics->input_dev->name = "aw8697-haptics";
	haptics->input_dev->close = aw8697_close;
	input_set_drvdata(haptics->input_dev, haptics);
	input_set_capability(haptics->input_dev, EV_FF, FF_RUMBLE);

	err = input_ff_create_memless(haptics->input_dev, NULL, aw8697_haptics_play);
	if (err)
		return dev_err_probe(haptics->dev, err, "failed to create FF device\n");

	err = input_register_device(haptics->input_dev);
	if (err)
		return dev_err_probe(haptics->dev, err,
				     "failed to register input device\n");

	return 0;
}

static void aw8697_remove(struct i2c_client *client)
{
	struct aw8697_data *haptics = i2c_get_clientdata(client);

	cancel_work_sync(&haptics->play_work);
	aw8697_stop(haptics);
}

static int aw8697_suspend(struct device *dev)
{
	struct aw8697_data *haptics = dev_get_drvdata(dev);

	cancel_work_sync(&haptics->play_work);
	haptics->level = 0;

	return aw8697_stop(haptics);
}

static DEFINE_SIMPLE_DEV_PM_OPS(aw8697_pm_ops, aw8697_suspend, NULL);

static const struct of_device_id aw8697_of_match[] = {
	{ .compatible = "awinic,aw8697" },
	{}
};
MODULE_DEVICE_TABLE(of, aw8697_of_match);

static struct i2c_driver aw8697_driver = {
	.driver = {
		.name = "aw8697-haptics",
		.of_match_table = aw8697_of_match,
		.pm = pm_ptr(&aw8697_pm_ops),
	},
	.probe = aw8697_probe,
	.remove = aw8697_remove,
};
module_i2c_driver(aw8697_driver);

MODULE_DESCRIPTION("Awinic AW8697 LRA Haptic Driver");
MODULE_LICENSE("GPL");
