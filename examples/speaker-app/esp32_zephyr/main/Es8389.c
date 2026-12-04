/*
 *
 *    Copyright (c) 2026 Project CHIP Authors
 *    All rights reserved.
 *
 *    Licensed under the Apache License, Version 2.0 (the "License");
 *    you may not use this file except in compliance with the License.
 *    You may obtain a copy of the License at
 *
 *        http://www.apache.org/licenses/LICENSE-2.0
 *
 *    Unless required by applicable law or agreed to in writing, software
 *    distributed under the License is distributed on an "AS IS" BASIS,
 *    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *    See the License for the specific language governing permissions and
 *    limitations under the License.
 */

/* Zephyr audio codec driver for the playback path of the Everest ES8389.
 *
 * The register values are those of the Espressif esp_codec_dev ES8389 driver
 * (Copyright 2025 Espressif Systems (Shanghai) CO LTD, Apache-2.0). The codec is
 * the I2S target and makes its clocks from the bit clock, so it needs no MCLK
 * signal. The bit clock must be 32 times the sample rate: two 16-bit slots.
 */

#define DT_DRV_COMPAT everest_es8389

#include <zephyr/audio/codec.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(es8389, CONFIG_AUDIO_CODEC_LOG_LEVEL);

#define REG_RESET 0x00
#define REG_MISC_CONTROL 0x01
#define REG_CLK_SOURCE 0x02
#define REG_CLK_ENABLE 0x03
#define REG_CLK_POWER 0x10
#define REG_ADC_FORMAT 0x20
#define REG_DAC_FORMAT 0x40
#define REG_DAC_VOLUME_LEFT 0x46
#define REG_DAC_VOLUME_RIGHT 0x47
#define REG_DAC_RAMP 0x4D
#define REG_ANALOG_POWER 0x61
#define REG_ANALOG_OUTPUT 0x64
#define REG_ANALOG_69 0x69
#define REG_CHIP_MISC 0xF0
#define REG_CSM_STATE 0xF1
#define REG_CHIP_ID1 0xFD
#define REG_CHIP_ID2 0xFE

#define CHIP_ID1 0x83
#define CHIP_ID2 0x89

/* REG_ADC_FORMAT and REG_DAC_FORMAT */
#define FORMAT_MUTE_MASK 0x03
#define FORMAT_I2S_16_BIT 0x60
/* REG_CLK_SOURCE: bit clock as the clock source, clocks not inverted */
#define CLK_SOURCE_SCLK 0x40
/* REG_MISC_CONTROL: codec is the I2S target */
#define MISC_CONTROL_TARGET 0x08
/* REG_CHIP_MISC: the ADC right channel does not carry the DAC reference */
#define CHIP_MISC_NO_DAC_REFERENCE 0x12

/* The volume registers have 0.5 dB steps, with 0 dB at this code */
#define VOLUME_0DB_CODE 191
#define VOLUME_MAX_CODE 255
#define VOLUME_STEPS_PER_DB 2

/* Time that the output needs to ramp down before the analog part is switched off */
#define OUTPUT_RAMP_DOWN_MS 70

#define SLOT_BITS 16
#define SLOTS 2

struct es8389_config {
	struct i2c_dt_spec bus;
};

struct es8389_data {
	uint8_t volume_code;
	bool mute;
};

struct reg_value {
	uint8_t reg;
	uint8_t value;
};

/* Clock dividers for a bit clock of 32 times the sample rate */
struct es8389_clock {
	uint32_t sample_rate;
	uint8_t reg04;
	uint8_t reg05;
	uint8_t reg06;
	uint8_t reg07;
	uint8_t reg08;
	uint8_t reg09;
	uint8_t reg0a;
	uint8_t reg0f;
	uint8_t reg11;
	uint8_t reg21;
	uint8_t reg22;
	uint8_t reg26;
	uint8_t reg30;
	uint8_t reg41;
	uint8_t reg42;
	uint8_t reg43;
	uint8_t regf0;
	uint8_t regf1;
	uint8_t reg16;
	uint8_t reg18;
	uint8_t reg19;
};

static const struct es8389_clock es8389_clocks[] = {
	{8000, 0x00, 0x57, 0x84, 0xD0, 0x03, 0xC1, 0xB0, 0x00, 0x00, 0x1F, 0x7F,
	 0xBF, 0xC0, 0xFF, 0x7F, 0x01, 0x12, 0x00, 0x09, 0x19, 0x07},
	{16000, 0x00, 0x55, 0x84, 0xD0, 0x01, 0xC1, 0x90, 0x00, 0x00, 0x1F, 0x7F,
	 0xBF, 0xC0, 0xFF, 0x7F, 0x00, 0x12, 0x00, 0x12, 0x31, 0x0E},
	{44100, 0x00, 0x45, 0xA4, 0xD0, 0x10, 0xD1, 0x80, 0x00, 0x00, 0x1F, 0x7F,
	 0xBF, 0xC0, 0x7F, 0x7F, 0x00, 0x12, 0x00, 0x35, 0x91, 0x28},
	{48000, 0x00, 0x45, 0xA4, 0xD0, 0x10, 0xD1, 0x80, 0x00, 0x00, 0x1F, 0x7F,
	 0xBF, 0xC0, 0x7F, 0x7F, 0x00, 0x12, 0x00, 0x35, 0x91, 0x28},
};

/* Power-up defaults, written once at init */
static const struct reg_value es8389_init_sequence[] = {
	{0xF3, 0x00},
	{REG_RESET, 0x7E},
	{0xF3, 0x38},
	{0x24, 0x64},
	{0x25, 0x04},
	{0x45, 0x03},
	{0x60, 0x2A},
	{REG_ANALOG_POWER, 0xC9},
	{0x62, 0x4F},
	{0x63, 0x06},
	{0x6B, 0x00},
	{0x6D, 0x16},
	{0x6E, 0xAA},
	{0x6F, 0x66},
	{0x70, 0x99},
	{0x23, 0x00},
	{0x72, 0x10},
	{0x73, 0x10},
	{REG_CLK_POWER, 0xC4},
	{REG_MISC_CONTROL, MISC_CONTROL_TARGET},
	{REG_CSM_STATE, 0x00},
	{0x12, 0x01},
	{0x13, 0x01},
	{0x14, 0x01},
	{0x15, 0x01},
	{0x16, 0x35},
	{0x17, 0x09},
	{0x18, 0x91},
	{0x19, 0x28},
	{0x1A, 0x01},
	{0x1B, 0x01},
	{0x1C, 0x11},
	{0x2A, 0x00},
	{REG_ADC_FORMAT, FORMAT_I2S_16_BIT},
	{REG_DAC_FORMAT, FORMAT_I2S_16_BIT},
	{REG_CHIP_MISC, 0x01},
	{REG_CLK_SOURCE, 0x00},
	{0x04, 0x00},
	{0x05, 0x10},
	{0x06, 0x00},
	{0x07, 0xC0},
	{0x08, 0x00},
	{0x09, 0xC0},
	{0x0A, 0x80},
	{0x0B, 0x04},
	{0x0C, 0x01},
	{0x0D, 0x00},
	{0x0F, 0x10},
	{0x21, 0x1F},
	{0x22, 0x7F},
	{0x2F, 0xC0},
	{0x30, 0xF4},
	{0x31, 0x00},
	{0x44, 0x00},
	{0x41, 0x7F},
	{0x42, 0x7F},
	{0x43, 0x10},
	{0x49, 0x0F},
	{0x4C, 0xC0},
	{REG_RESET, 0x00},
	{REG_CLK_ENABLE, 0xC1},
	{REG_RESET, 0x01},
	{REG_DAC_RAMP, 0x00},
	{0x26, VOLUME_0DB_CODE},
	{0x27, VOLUME_0DB_CODE},
	{0x28, VOLUME_0DB_CODE},
	{REG_DAC_VOLUME_LEFT, VOLUME_0DB_CODE},
	{REG_DAC_VOLUME_RIGHT, VOLUME_0DB_CODE},
	{0x48, 0xBE},
	{REG_CLK_SOURCE, CLK_SOURCE_SCLK},
	{REG_CHIP_MISC, CHIP_MISC_NO_DAC_REFERENCE},
};

static int es8389_write(const struct device *dev, uint8_t reg, uint8_t value)
{
	const struct es8389_config *config = dev->config;

	return i2c_reg_write_byte_dt(&config->bus, reg, value);
}

static int es8389_update(const struct device *dev, uint8_t reg, uint8_t mask, uint8_t value)
{
	const struct es8389_config *config = dev->config;

	return i2c_reg_update_byte_dt(&config->bus, reg, mask, value);
}

static int es8389_write_sequence(const struct device *dev, const struct reg_value *sequence,
				 size_t count)
{
	for (size_t i = 0; i < count; i++) {
		int ret = es8389_write(dev, sequence[i].reg, sequence[i].value);

		if (ret < 0) {
			LOG_ERR("Write of register 0x%02x failed (%d)", sequence[i].reg, ret);
			return ret;
		}
	}

	return 0;
}

static int es8389_set_clock(const struct device *dev, const struct es8389_clock *clock)
{
	const struct reg_value sequence[] = {
		{0x04, clock->reg04}, {0x05, clock->reg05}, {0x06, clock->reg06},
		{0x07, clock->reg07}, {0x08, clock->reg08}, {0x09, clock->reg09},
		{0x0A, clock->reg0a}, {0x11, clock->reg11}, {0x21, clock->reg21},
		{0x22, clock->reg22}, {0x26, clock->reg26}, {0x41, clock->reg41},
		{0x42, clock->reg42}, {REG_CSM_STATE, clock->regf1},
		{0x16, clock->reg16}, {0x18, clock->reg18}, {0x19, clock->reg19},
	};
	int ret;

	ret = es8389_write_sequence(dev, sequence, ARRAY_SIZE(sequence));
	if (ret < 0) {
		return ret;
	}

	ret = es8389_update(dev, 0x0F, 0xC0, clock->reg0f);
	if (ret == 0) {
		ret = es8389_update(dev, 0x30, 0xC0, clock->reg30);
	}
	if (ret == 0) {
		ret = es8389_update(dev, 0x43, 0x81, clock->reg43);
	}
	if (ret == 0) {
		ret = es8389_update(dev, REG_CHIP_MISC, 0x73, clock->regf0);
	}

	return ret;
}

static int es8389_apply_volume(const struct device *dev)
{
	struct es8389_data *data = dev->data;
	int ret;

	ret = es8389_write(dev, REG_DAC_VOLUME_LEFT, data->volume_code);
	if (ret == 0) {
		ret = es8389_write(dev, REG_DAC_VOLUME_RIGHT, data->volume_code);
	}
	if (ret == 0) {
		ret = es8389_update(dev, REG_DAC_FORMAT, FORMAT_MUTE_MASK,
				    data->mute ? FORMAT_MUTE_MASK : 0);
	}

	return ret;
}

static int es8389_configure(const struct device *dev, struct audio_codec_cfg *cfg)
{
	const struct i2s_config *i2s = &cfg->dai_cfg.i2s;
	const struct es8389_clock *clock = NULL;
	int ret;

	if (cfg->dai_type != AUDIO_DAI_TYPE_I2S) {
		LOG_ERR("Unsupported DAI type %d", cfg->dai_type);
		return -ENOTSUP;
	}
	if (cfg->dai_route != AUDIO_ROUTE_PLAYBACK) {
		LOG_ERR("Only the playback route is supported");
		return -ENOTSUP;
	}
	if (i2s->word_size != SLOT_BITS || i2s->channels != SLOTS) {
		LOG_ERR("Only %d slots of %d bits are supported", SLOTS, SLOT_BITS);
		return -ENOTSUP;
	}

	for (size_t i = 0; i < ARRAY_SIZE(es8389_clocks); i++) {
		if (es8389_clocks[i].sample_rate == i2s->frame_clk_freq) {
			clock = &es8389_clocks[i];
			break;
		}
	}
	if (clock == NULL) {
		LOG_ERR("Unsupported sample rate %u", i2s->frame_clk_freq);
		return -ENOTSUP;
	}

	ret = es8389_set_clock(dev, clock);
	if (ret == 0) {
		ret = es8389_update(dev, REG_ADC_FORMAT, 0xFC, FORMAT_I2S_16_BIT);
	}
	if (ret == 0) {
		ret = es8389_update(dev, REG_DAC_FORMAT, 0xFC, FORMAT_I2S_16_BIT);
	}
	if (ret < 0) {
		LOG_ERR("Configure failed (%d)", ret);
	}

	return ret;
}

static void es8389_start_output(const struct device *dev)
{
	static const struct reg_value sequence[] = {
		{REG_DAC_RAMP, 0x00},
	};
	static const struct reg_value power_on[] = {
		{REG_ANALOG_POWER, 0xD9}, {REG_ANALOG_OUTPUT, 0x8F}, {REG_CLK_POWER, 0xE4},
		{REG_RESET, 0x01},        {REG_CLK_ENABLE, 0xC3},    {0x24, 0x6A},
		{0x25, 0x0A},
	};
	int ret;

	ret = es8389_write_sequence(dev, sequence, ARRAY_SIZE(sequence));
	if (ret == 0) {
		ret = es8389_update(dev, REG_ANALOG_69, 0x20, 0x20);
	}
	if (ret == 0) {
		ret = es8389_write_sequence(dev, power_on, ARRAY_SIZE(power_on));
	}
	if (ret == 0) {
		ret = es8389_apply_volume(dev);
	}
	if (ret < 0) {
		LOG_ERR("Start of the output failed (%d)", ret);
	}
}

static void es8389_stop_output(const struct device *dev)
{
	static const struct reg_value power_off[] = {
		{REG_ANALOG_POWER, 0x59},
		{REG_ANALOG_OUTPUT, 0x00},
		{REG_CLK_ENABLE, 0x00},
		{REG_RESET, 0x7E},
	};
	int ret;

	ret = es8389_update(dev, REG_DAC_FORMAT, FORMAT_MUTE_MASK, FORMAT_MUTE_MASK);
	if (ret == 0) {
		ret = es8389_write(dev, REG_CLK_POWER, 0xD4);
	}
	k_msleep(OUTPUT_RAMP_DOWN_MS);
	if (ret == 0) {
		ret = es8389_write_sequence(dev, power_off, ARRAY_SIZE(power_off));
	}
	if (ret < 0) {
		LOG_ERR("Stop of the output failed (%d)", ret);
	}
}

/* The output volume is in whole dB, from -95 to +32. */
static int es8389_set_property(const struct device *dev, audio_property_t property,
			       audio_channel_t channel, audio_property_value_t val)
{
	struct es8389_data *data = dev->data;

	ARG_UNUSED(channel);

	switch (property) {
	case AUDIO_PROPERTY_OUTPUT_VOLUME:
		data->volume_code = (uint8_t)CLAMP(
			VOLUME_0DB_CODE + val.vol * VOLUME_STEPS_PER_DB, 0, VOLUME_MAX_CODE);
		return 0;
	case AUDIO_PROPERTY_OUTPUT_MUTE:
		data->mute = val.mute;
		return 0;
	default:
		return -ENOTSUP;
	}
}

static int es8389_apply_properties(const struct device *dev)
{
	return es8389_apply_volume(dev);
}

static DEVICE_API(audio_codec, es8389_api) = {
	.configure = es8389_configure,
	.start_output = es8389_start_output,
	.stop_output = es8389_stop_output,
	.set_property = es8389_set_property,
	.apply_properties = es8389_apply_properties,
};

static int es8389_init(const struct device *dev)
{
	const struct es8389_config *config = dev->config;
	struct es8389_data *data = dev->data;
	uint8_t id1 = 0;
	uint8_t id2 = 0;
	int ret;

	if (!i2c_is_ready_dt(&config->bus)) {
		LOG_ERR("I2C controller not ready");
		return -ENODEV;
	}

	ret = i2c_reg_read_byte_dt(&config->bus, REG_CHIP_ID1, &id1);
	if (ret == 0) {
		ret = i2c_reg_read_byte_dt(&config->bus, REG_CHIP_ID2, &id2);
	}
	if (ret < 0) {
		LOG_ERR("Failed to read the chip id (%d)", ret);
		return ret;
	}
	if (id1 != CHIP_ID1 || id2 != CHIP_ID2) {
		LOG_ERR("Not an ES8389: chip id 0x%02x%02x", id1, id2);
		return -ENODEV;
	}

	data->volume_code = VOLUME_0DB_CODE;
	data->mute = false;

	return es8389_write_sequence(dev, es8389_init_sequence, ARRAY_SIZE(es8389_init_sequence));
}

#define ES8389_INST(idx)                                                                           \
	static const struct es8389_config es8389_config_##idx = {                                  \
		.bus = I2C_DT_SPEC_INST_GET(idx),                                                  \
	};                                                                                         \
	static struct es8389_data es8389_data_##idx;                                               \
	DEVICE_DT_INST_DEFINE(idx, es8389_init, NULL, &es8389_data_##idx, &es8389_config_##idx,    \
			      POST_KERNEL, CONFIG_AUDIO_CODEC_INIT_PRIORITY, &es8389_api)

DT_INST_FOREACH_STATUS_OKAY(ES8389_INST)
