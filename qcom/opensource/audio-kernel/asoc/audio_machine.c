// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2016-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/of_gpio.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/input.h>
#include <linux/i2c.h>
#include <linux/soc/qcom/socinfo.h>
#include <linux/version.h>
#include <linux/of_device.h>
#if IS_ENABLED(CONFIG_QCOM_WCD_USBSS_I2C)
#include <linux/soc/qcom/wcd939x-i2c.h>
#endif
#include <linux/soc/qcom/fsa4480-i2c.h>
#include <linux/pm_qos.h>
#include <sound/control.h>
#include <sound/core.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/info.h>
#include <soc/snd_event.h>
#include <dsp/audio_prm.h>
#include <soc/swr-common.h>
#include <soc/soundwire.h>
#include "device_event.h"
#include "asoc/msm-cdc-pinctrl.h"
#include "asoc/wcd-mbhc-v2.h"
#include "codecs/wcd939x/wcd939x-mbhc.h"
#include "codecs/wcd9378/wcd9378-mbhc.h"
#include "codecs/wsa884x/wsa884x.h"
#include "codecs/wsa883x/wsa883x.h"
#include "codecs/wcd939x/wcd939x.h"
#include "codecs/wcd9378/wcd9378.h"
#include "codecs/wcd937x/wcd937x-mbhc.h"
#include "codecs/wcd937x/wcd937x.h"
#include "codecs/lpass-cdc/lpass-cdc.h"
#include <bindings/audio-codec-port-types.h>
#include "codecs/lpass-cdc/lpass-cdc-wsa-macro.h"
#include "canoe-port-config.h"
#include "msm-audio-defs.h"
#include "msm_common.h"
#include "msm_dailink.h"

#define DRV_NAME "canoe-asoc-snd"
#define __CHIPSET__ "CANOE "
#define MSM_DAILINK_NAME(name) (__CHIPSET__#name)

#define WCD9XXX_MBHC_DEF_RLOADS     5
#define WCD9XXX_MBHC_DEF_BUTTONS    8
#define CODEC_EXT_CLK_RATE          9600000
#define DEV_NAME_STR_LEN            32
#define WCD_MBHC_HS_V_MAX           1600

#define WCN_CDC_SLIM_RX_CH_MAX 2
#define WCN_CDC_SLIM_TX_CH_MAX 2
#define WCN_CDC_SLIM_TX_CH_MAX_FM 3
#define WCN_CDC_SLIM_TX_CH_MAX_LITO 3

/* Number of WSAs */
#define MONO_SPEAKER    1
#define STEREO_SPEAKER  2
#define QUAD_SPEAKER    4

enum {
	WCD937X_DEV_INDEX,
	WCD939X_DEV_INDEX,
	WCD9378_DEV_INDEX,
};

struct msm_asoc_mach_data {
	struct snd_info_entry *codec_root;
	struct msm_common_pdata *common_pdata;
	int usbc_en2_gpio; /* used by gpio driver API */
	struct device_node *dmic01_gpio_p; /* used by pinctrl API */
	struct device_node *dmic23_gpio_p; /* used by pinctrl API */
	struct device_node *dmic45_gpio_p; /* used by pinctrl API */
	struct device_node *dmic67_gpio_p; /* used by pinctrl API */
	struct pinctrl *usbc_en2_gpio_p; /* used by pinctrl API */
	bool is_afe_config_done;
	struct device_node *fsa_handle;
	struct device_node *wcd_usbss_handle;
	struct clk *lpass_audio_hw_vote;
	int core_audio_vote_count;
	u32 wsa_max_devs;
	int wcd_disabled;
	int (*get_dev_num)(struct snd_soc_component *);
	int backend_used;
	struct prm_earpa_hw_intf_config upd_config;
	bool dedicated_wsa2; /* used to define how wsa2 slave devices are used */
	int wcd_used;
};

static bool is_initial_boot;
static int dmic_0_1_gpio_cnt;
static int dmic_2_3_gpio_cnt;
static int dmic_4_5_gpio_cnt;
static int dmic_6_7_gpio_cnt;

static void *def_wcd_mbhc_cal(void);

static int msm_rx_tx_codec_init(struct snd_soc_pcm_runtime*);
static int msm_int_wsa_init(struct snd_soc_pcm_runtime*);
static int msm_int_wsa881x_init(struct snd_soc_pcm_runtime *);
static int msm_int_wsa884x_init(struct snd_soc_pcm_runtime*);
static int msm_int_wsa883x_init(struct snd_soc_pcm_runtime*);
static int msm_int_wsa2_init(struct snd_soc_pcm_runtime *);
static int msm_int_wsa884x_2_init(struct snd_soc_pcm_runtime *);
static int msm_int_wsa883x_2_init(struct snd_soc_pcm_runtime *);

/*
 * Need to report LINEIN
 * if R/L channel impedance is larger than 5K ohm
 */
static struct wcd_mbhc_config wcd_mbhc_cfg = {
	.read_fw_bin = false,
	.calibration = NULL,
	.detect_extn_cable = true,
	.mono_stero_detection = false,
	.swap_gnd_mic = NULL,
	.hs_ext_micbias = true,
	.key_code[0] = KEY_MEDIA,
	.key_code[1] = KEY_VOICECOMMAND,
	.key_code[2] = KEY_VOLUMEUP,
	.key_code[3] = KEY_VOLUMEDOWN,
	.key_code[4] = 0,
	.key_code[5] = 0,
	.key_code[6] = 0,
	.key_code[7] = 0,
	.linein_th = 5000,
	.moisture_en = false,
	.mbhc_micbias = MIC_BIAS_2,
	.anc_micbias = MIC_BIAS_2,
	.enable_anc_mic_detect = false,
	.moisture_duty_cycle_en = true,
};

static bool msm_usbc_swap_gnd_mic(struct snd_soc_component *component, bool active)
{
	int ret = -EOPNOTSUPP;
	struct snd_soc_card *card = component->card;
	struct msm_asoc_mach_data *pdata =
				snd_soc_card_get_drvdata(card);

	if (!pdata->wcd_usbss_handle && !pdata->fsa_handle)
		return false;

	if (pdata->fsa_handle)
		return !fsa4480_switch_event(pdata->fsa_handle, FSA_MIC_GND_SWAP);
#if IS_ENABLED(CONFIG_QCOM_WCD_USBSS_I2C)
	if (wcd_mbhc_cfg.usbss_hsj_connect_enable)
		ret = wcd_usbss_switch_update(WCD_USBSS_GND_MIC_SWAP_HSJ,
					      WCD_USBSS_CABLE_CONNECT);
	else if (wcd_mbhc_cfg.enable_usbc_analog)
		ret = wcd_usbss_switch_update(WCD_USBSS_GND_MIC_SWAP_AATC,
					      WCD_USBSS_CABLE_CONNECT);
#endif
	return ret == 0;
}

static void msm_parse_upd_configuration(struct platform_device *pdev,
					struct msm_asoc_mach_data *pdata)
{
	int ret = 0;
	u32 dt_values[2];

	if (!pdev || !pdata)
		return;

	ret = of_property_read_string(pdev->dev.of_node,
		"qcom,upd_backends_used", &pdata->upd_config.backend_used);
	if (ret) {
		pr_debug("%s:could not find %s entry in dt\n",
			__func__, "qcom,upd_backends_used");
		return;
	}

	ret = of_property_read_u32_array(pdev->dev.of_node,
			"qcom,upd_lpass_reg_addr", dt_values, MAX_EARPA_REG);
	if (ret) {
		pr_debug("%s: could not find %s entry in dt\n",
				__func__, "qcom,upd_lpass_reg_addr");
		return;
	} else {
		pdata->upd_config.ear_pa_hw_reg_cfg.lpass_cdc_rx0_rx_path_ctl_phy_addr =
									dt_values[0];
		pdata->upd_config.ear_pa_hw_reg_cfg.lpass_wr_fifo_reg_phy_addr =
								dt_values[1];
	}

	ret = of_property_read_u32(pdev->dev.of_node,
			"qcom,upd_ear_pa_reg_addr", &pdata->upd_config.ear_pa_pkd_reg_addr);
	if (ret) {
		pr_debug("%s: could not find %s entry in dt\n",
			__func__, "qcom,upd_ear_pa_reg_addr");
	}
}

static void msm_set_upd_config(struct snd_soc_pcm_runtime *rtd)
{
	int val1 = 0, val2 = 0, ret = 0;
	u8  dev_num = 0;
	struct snd_soc_component *component = NULL;
	struct msm_asoc_mach_data *pdata = NULL;
	char wcd_name[20];

	if (!rtd) {
		pr_err_ratelimited("%s: rtd is NULL\n", __func__);
		return;
	}

	pdata = snd_soc_card_get_drvdata(rtd->card);
	if (!pdata) {
		pr_err_ratelimited("%s: pdata is NULL\n", __func__);
		return;
	}

	if (!pdata->upd_config.ear_pa_hw_reg_cfg.lpass_cdc_rx0_rx_path_ctl_phy_addr ||
		!pdata->upd_config.ear_pa_hw_reg_cfg.lpass_wr_fifo_reg_phy_addr ||
                !pdata->upd_config.ear_pa_pkd_reg_addr) {
		pr_err_ratelimited("%s: upd static configuration is not set\n", __func__);
		return;
	}

	if (!strcmp(pdata->upd_config.backend_used, "wsa")) {
		if (pdata->wsa_max_devs > 0) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.1");
			if (!component) {
				pr_err("%s: %s component is NULL\n", __func__,
					"wsa-codec.1");
				return;
			}
		} else {
			pr_err("%s wsa_max_devs are NULL\n", __func__);
			return;
		}
	} else {
		if (pdata->wcd_used == WCD9378_DEV_INDEX)
			strscpy(wcd_name, WCD9378_DRV_NAME, sizeof(WCD9378_DRV_NAME));
		else if (pdata->wcd_used == WCD937X_DEV_INDEX)
			strscpy(wcd_name, WCD937X_DRV_NAME, sizeof(WCD937X_DRV_NAME));
		else
			strscpy(wcd_name, WCD939X_DRV_NAME, sizeof(WCD939X_DRV_NAME));
		component = snd_soc_rtdcom_lookup(rtd, wcd_name);
		if (!component) {
			pr_err("%s component is NULL\n", __func__);
			return;
		}
	}

	if (!strcmp(pdata->upd_config.backend_used, "wsa")) {
		if (strstr(rtd->card->name, "wsa883x"))
			pdata->get_dev_num = wsa883x_codec_get_dev_num;
		else
			pdata->get_dev_num = wsa884x_codec_get_dev_num;
	} else {
		if (pdata->wcd_used == WCD9378_DEV_INDEX) {
			pdata->get_dev_num = wcd9378_codec_get_dev_num;
		} else if (pdata->wcd_used == WCD937X_DEV_INDEX) {
			pdata->get_dev_num = wcd937x_codec_get_dev_num;
		} else {
			pdata->get_dev_num = wcd939x_codec_get_dev_num;
		}
	}

	if (!pdata->get_dev_num) {
		pr_err("%s: get_dev_num is NULL\n", __func__);
		return;
	}

	dev_num = pdata->get_dev_num(component);
	if (dev_num < 0 || dev_num > 6) {
		pr_err_ratelimited("%s: invalid slave dev num : %d\n", __func__,
							dev_num);
		return;
	}

	pdata->upd_config.ear_pa_pkd_cfg.ear_pa_enable_pkd_reg_addr =
				pdata->upd_config.ear_pa_pkd_reg_addr & 0xFFFF;
	pdata->upd_config.ear_pa_pkd_cfg.ear_pa_disable_pkd_reg_addr =
				pdata->upd_config.ear_pa_pkd_reg_addr & 0xFFFF;

	val1 = val2 = 0;

	/* bits 16:19 carry command id */
	val1 |= 1 << 16;

	/* bits 20:23 carry swr device number */
	val1 |= dev_num << 20;

	/*
	 * bits 24:31 carry 8 bit data to disable or enable ear pa
	 * for wcd 7bit is global enable bit - 1 -enable. 0 - disable
	 * for wsa 0bit is global enable bit - 1 -enable, 0 - disable
	*/
	val2 = val1;

	if (!strcmp(pdata->upd_config.backend_used, "wsa"))
		val1 |= 1 << 24;
	else
		val1 |= 1 << 31;

	pdata->upd_config.ear_pa_pkd_cfg.ear_pa_enable_pkd_reg_addr |= val1;
	pdata->upd_config.ear_pa_pkd_cfg.ear_pa_disable_pkd_reg_addr |= val2;

	ret = audio_prm_set_cdc_earpa_duty_cycling_req(&pdata->upd_config, 1);
	if (ret < 0) {
		pr_err_ratelimited("%s: upd cdc duty cycling registration failed\n", __func__);
		return;
	}

	pr_debug("%s: upd cdc duty cycling registration done successfully!\n", __func__);
}

static struct snd_soc_ops msm_common_be_ops = {
	.hw_params = msm_common_snd_hw_params,
	.startup = msm_common_snd_startup,
	.shutdown = msm_common_snd_shutdown,
};

static int msm_dmic_event(struct snd_soc_dapm_widget *w,
			  struct snd_kcontrol *kcontrol, int event)
{
	struct msm_asoc_mach_data *pdata = NULL;
	struct snd_soc_component *component = snd_soc_dapm_to_component(w->dapm);
	int ret = 0;
	u32 dmic_idx;
	int *dmic_gpio_cnt;
	struct device_node *dmic_gpio;
	char  *wname;

	wname = strpbrk(w->name, "01234567");
	if (!wname) {
		dev_err_ratelimited(component->dev, "%s: widget not found\n", __func__);
		return -EINVAL;
	}

	ret = kstrtouint(wname, 10, &dmic_idx);
	if (ret < 0) {
		dev_err_ratelimited(component->dev, "%s: Invalid DMIC line on the codec\n",
			__func__);
		return -EINVAL;
	}

	pdata = snd_soc_card_get_drvdata(component->card);

	switch (dmic_idx) {
	case 0:
	case 1:
		dmic_gpio_cnt = &dmic_0_1_gpio_cnt;
		dmic_gpio = pdata->dmic01_gpio_p;
		break;
	case 2:
	case 3:
		dmic_gpio_cnt = &dmic_2_3_gpio_cnt;
		dmic_gpio = pdata->dmic23_gpio_p;
		break;
	case 4:
	case 5:
		dmic_gpio_cnt = &dmic_4_5_gpio_cnt;
		dmic_gpio = pdata->dmic45_gpio_p;
		break;
	case 6:
	case 7:
		dmic_gpio_cnt = &dmic_6_7_gpio_cnt;
		dmic_gpio = pdata->dmic67_gpio_p;
		break;
	default:
		dev_err_ratelimited(component->dev, "%s: Invalid DMIC Selection\n",
			__func__);
		return -EINVAL;
	}

	dev_dbg(component->dev, "%s: event %d DMIC%d dmic_gpio_cnt %d\n",
			__func__, event, dmic_idx, *dmic_gpio_cnt);

	switch (event) {
	case SND_SOC_DAPM_PRE_PMU:
		(*dmic_gpio_cnt)++;
		if (*dmic_gpio_cnt == 1) {
			ret = msm_cdc_pinctrl_select_active_state(
						dmic_gpio);
			if (ret < 0) {
				pr_err_ratelimited("%s: gpio set cannot be activated %sd",
					__func__, "dmic_gpio");
				return ret;
			}
		}

		break;
	case SND_SOC_DAPM_POST_PMD:
		(*dmic_gpio_cnt)--;
		if (*dmic_gpio_cnt == 0) {
			ret = msm_cdc_pinctrl_select_sleep_state(
					dmic_gpio);
			if (ret < 0) {
				pr_err_ratelimited("%s: gpio set cannot be de-activated %sd",
					__func__, "dmic_gpio");
				return ret;
			}
		}
		break;
	default:
		pr_err_ratelimited("%s: invalid DAPM event %d\n", __func__, event);
		return -EINVAL;
	}
	return 0;
}

static const struct snd_soc_dapm_widget msm_int_dapm_widgets[] = {
	SND_SOC_DAPM_MIC("Analog Mic1", NULL),
	SND_SOC_DAPM_MIC("Analog Mic2", NULL),
	SND_SOC_DAPM_MIC("Analog Mic3", NULL),
	SND_SOC_DAPM_MIC("Analog Mic4", NULL),
	SND_SOC_DAPM_MIC("Analog Mic5", NULL),
	SND_SOC_DAPM_MIC("Digital Mic0", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic1", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic2", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic3", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic4", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic5", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic6", msm_dmic_event),
	SND_SOC_DAPM_MIC("Digital Mic7", msm_dmic_event),
};

#ifndef CONFIG_AUDIO_BTFM_PROXY
static int msm_wcn_init(struct snd_soc_pcm_runtime *rtd)
{
	unsigned int rx_ch[WCN_CDC_SLIM_RX_CH_MAX] = {157, 158};
	unsigned int tx_ch[WCN_CDC_SLIM_TX_CH_MAX]  = {159, 160};
	struct snd_soc_dai *codec_dai = snd_soc_rtd_to_codec(rtd, 0);
	int ret = 0;

	ret = snd_soc_dai_set_channel_map(codec_dai, ARRAY_SIZE(tx_ch),
					   tx_ch, ARRAY_SIZE(rx_ch), rx_ch);
	if (ret)
		return ret;

	msm_common_dai_link_init(rtd);
    return ret;
}
#endif

static int msm_wcn_init_btfm(struct snd_soc_pcm_runtime *rtd)
{
	unsigned int rx_ch[WCN_CDC_SLIM_RX_CH_MAX] = {157, 158};
	unsigned int tx_ch[WCN_CDC_SLIM_TX_CH_MAX_FM]  = {159, 160, 161};
	struct snd_soc_dai *codec_dai = snd_soc_rtd_to_codec(rtd, 0);
	int ret = 0;

	ret = snd_soc_dai_set_channel_map(codec_dai, ARRAY_SIZE(tx_ch),
					   tx_ch, ARRAY_SIZE(rx_ch), rx_ch);
	if (ret)
		return ret;

	msm_common_dai_link_init(rtd);
	return ret;
}

static struct snd_info_entry *msm_snd_info_create_subdir(struct module *mod,
				const char *name,
				struct snd_info_entry *parent)
{
	struct snd_info_entry *entry;

	entry = snd_info_create_module_entry(mod, name, parent);
	if (!entry)
		return NULL;
	entry->mode = S_IFDIR | 0555;
	if (snd_info_register(entry) < 0) {
		snd_info_free_entry(entry);
		return NULL;
	}
	return entry;
}

static void *def_wcd_mbhc_cal(void)
{
	void *wcd_mbhc_cal;
	struct wcd_mbhc_btn_detect_cfg *btn_cfg;
	u16 *btn_high;

	wcd_mbhc_cal = kzalloc(WCD_MBHC_CAL_SIZE(WCD_MBHC_DEF_BUTTONS,
				WCD9XXX_MBHC_DEF_RLOADS), GFP_KERNEL);
	if (!wcd_mbhc_cal)
		return NULL;

	WCD_MBHC_CAL_PLUG_TYPE_PTR(wcd_mbhc_cal)->v_hs_max = WCD_MBHC_HS_V_MAX;
	WCD_MBHC_CAL_BTN_DET_PTR(wcd_mbhc_cal)->num_btn = WCD_MBHC_DEF_BUTTONS;
	btn_cfg = WCD_MBHC_CAL_BTN_DET_PTR(wcd_mbhc_cal);
	btn_high = ((void *)&btn_cfg->_v_btn_low) +
		(sizeof(btn_cfg->_v_btn_low[0]) * btn_cfg->num_btn);

	btn_high[0] = 75;
	btn_high[1] = 150;
	btn_high[2] = 237;
	btn_high[3] = 500;
	btn_high[4] = 500;
	btn_high[5] = 500;
	btn_high[6] = 500;
	btn_high[7] = 500;

	return wcd_mbhc_cal;
}

/* Digital audio interface glue - connects codec <---> CPU */
static struct snd_soc_dai_link msm_common_be_dai_links[] = {
	/* Proxy Tx BACK END DAI Link */
	{
		.name = LPASS_BE_RT_PROXY_PCM_TX,
		.stream_name = LPASS_BE_RT_PROXY_PCM_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(proxy_tx),
	},
	{
		.name = LPASS_BE_RT_PROXY_PCM_TX_2,
		.stream_name = LPASS_BE_RT_PROXY_PCM_TX_2,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(proxy_tx2),
	},
	/* Proxy Rx BACK END DAI Link */
	{
		.name = LPASS_BE_RT_PROXY_PCM_RX,
		.stream_name = LPASS_BE_RT_PROXY_PCM_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(proxy_rx),
	},
	{
		.name = LPASS_BE_USB_AUDIO_RX,
		.stream_name = LPASS_BE_USB_AUDIO_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(usb_audio_rx),
	},
	{
		.name = LPASS_BE_RT_PROXY_PCM_RX_2,
		.stream_name = LPASS_BE_RT_PROXY_PCM_RX_2,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(proxy_rx2),
	},
	{
		.name = LPASS_BE_USB_AUDIO_TX,
		.stream_name = LPASS_BE_USB_AUDIO_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(usb_audio_tx),
	},
	{
		.name = LPASS_BE_PCM_DUMMY_TX_0,
		.stream_name = LPASS_BE_PCM_DUMMY_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(pcm_dummy_tx0),
	},
	/* Dummy Dev Rx BACK END DAI Link */
	{
		.name = LPASS_BE_PCM_DUMMY_RX_0,
		.stream_name = LPASS_BE_PCM_DUMMY_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(pcm_dummy_rx0),
	},
	/* Dummy Dev Tx BACK END DAI Link */
	{
		.name = LPASS_BE_PCM_DUMMY_TX_1,
		.stream_name = LPASS_BE_PCM_DUMMY_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(pcm_dummy_tx1),
	},
};

static struct snd_soc_dai_link msm_swr_haptics_be_dai_links[] = {
	{
		.name = LPASS_BE_RX_CDC_DMA_RX_6,
		.stream_name = LPASS_BE_RX_CDC_DMA_RX_6,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(rx_dma_rx6),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_4,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_4,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_rx4),
	},
};

#ifndef CONFIG_AUDIO_BTFM_PROXY
static struct snd_soc_dai_link msm_wcn_be_dai_links[] = {
	{
		.name = LPASS_BE_SLIMBUS_7_RX,
		.stream_name = LPASS_BE_SLIMBUS_7_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.init = &msm_wcn_init,
		.ops = &msm_common_be_ops,
		/* dai link has playback support */
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(slimbus_7_rx),
	},
	{
		.name = LPASS_BE_SLIMBUS_7_TX,
		.stream_name = LPASS_BE_SLIMBUS_7_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(slimbus_7_tx),
	},
};
#else
static struct snd_soc_dai_link msm_wcn_be_dai_links[] = {
        {
                .name = LPASS_BE_BTFM_PROXY_RX_0,
                .stream_name = LPASS_BE_BTFM_PROXY_RX_0,
                .playback_only = 1,
                .trigger = {SND_SOC_DPCM_TRIGGER_POST,
                        SND_SOC_DPCM_TRIGGER_POST},
                .ops = &msm_common_be_ops,
                /* dai link has playback support */
                .ignore_pmdown_time = 1,
                .ignore_suspend = 1,
                SND_SOC_DAILINK_REG(btfm_0_rx),
        },
        {
                .name = LPASS_BE_BTFM_PROXY_TX_0,
                .stream_name = LPASS_BE_BTFM_PROXY_TX_0,
                .capture_only = 1,
                .trigger = {SND_SOC_DPCM_TRIGGER_POST,
                        SND_SOC_DPCM_TRIGGER_POST},
                .ops = &msm_common_be_ops,
                .ignore_suspend = 1,
                SND_SOC_DAILINK_REG(btfm_0_tx),
        },
	{
		.name = LPASS_BE_BTFM_AUD_TX_3,
		.stream_name = LPASS_BE_BTFM_AUD_TX_3,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(fm_0_tx),
	},
};
static struct snd_soc_dai_link msm_wcn_be_dai_links_ext[] = {
	{
		.name = LPASS_BE_BTFM_PROXY_RX_1,
		.stream_name = LPASS_BE_BTFM_PROXY_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		/* dai link has playback support */
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(btfm_1_rx),
	},
	{
		.name = LPASS_BE_BTFM_PROXY_TX_1,
		.stream_name = LPASS_BE_BTFM_PROXY_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(btfm_1_tx),
	},
};
#endif

static struct snd_soc_dai_link msm_wcn_fm_be_dai_links_ext[] = {
	{
		.name = LPASS_BE_SLIMBUS_8_TX,
		.stream_name = LPASS_BE_SLIMBUS_8_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.init = &msm_wcn_init_btfm,
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(slimbus_8_fmtx),
	},
};

static struct snd_soc_dai_link msm_wcn_btfm_slim_be_dai_links[] = {
	{
		.name = LPASS_BE_SLIMBUS_7_RX,
		.stream_name = LPASS_BE_SLIMBUS_7_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.init = &msm_wcn_init_btfm,
		.ops = &msm_common_be_ops,
		/* dai link has playback support */
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(slimbus_7_rx),
	},
	{
		.name = LPASS_BE_SLIMBUS_7_TX,
		.stream_name = LPASS_BE_SLIMBUS_7_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(slimbus_7_tx),
	},
	{
		.name = LPASS_BE_SLIMBUS_8_TX,
		.stream_name = LPASS_BE_SLIMBUS_8_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(slimbus_8_tx),
	},
};

static struct snd_soc_dai_link ext_disp_be_dai_link[] = {
	/* DISP PORT BACK END DAI Link for DP0 */
	{
		.name = LPASS_BE_DISPLAY_PORT_RX_0,
		.stream_name = LPASS_BE_DISPLAY_PORT_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(display_port),
	},
	/* DISP PORT BACK END DAI Link for DP1*/
	{
		.name = LPASS_BE_DISPLAY_PORT_RX_1,
		.stream_name = LPASS_BE_DISPLAY_PORT_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(display_port1),
	},
};

static struct snd_soc_dai_link msm_wsa8855_cdc_dma_be_dai_links[] = {
	/* WSA8855 CDC DMA Backend DAI Links */
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_3,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_3,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_rx3),
		.init = &msm_int_wsa_init,
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_3,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_3,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_tx3),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_2,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_2,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(cps_feedback),
	},
};

static struct snd_soc_dai_link msm_wsa_cdc_dma_be_dai_links[] = {
	/* WSA CDC DMA Backend DAI Links */
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_0,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_rx0),
		.init = &msm_int_wsa_init,
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_1,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_rx1),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_1,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_tx1),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_0,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_0,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		/* .no_host_mode = SND_SOC_DAI_LINK_NO_HOST, */
		SND_SOC_DAILINK_REG(vi_feedback),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_2,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_2,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		/* .no_host_mode = SND_SOC_DAI_LINK_NO_HOST, */
		SND_SOC_DAILINK_REG(cps_feedback),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_0_VIRT,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_0_VIRT,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_dma_rx0),
		.init = &msm_int_wsa_init,
	},
};

static struct snd_soc_dai_link msm_wsa2_cdc_dma_be_dai_links[] = {
	/* WSA2 CDC DMA Backend DAI Links */
	{
		.name = LPASS_BE_WSA2_CDC_DMA_RX_0,
		.stream_name = LPASS_BE_WSA2_CDC_DMA_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa2_dma_rx0),
		.init = &msm_int_wsa2_init,
	},
	{
		.name = LPASS_BE_WSA2_CDC_DMA_RX_1,
		.stream_name = LPASS_BE_WSA2_CDC_DMA_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa2_dma_rx1),
	},
	{
		.name = LPASS_BE_WSA2_CDC_DMA_TX_1,
		.stream_name = LPASS_BE_WSA2_CDC_DMA_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa2_dma_tx1),
	},
	{
		.name = LPASS_BE_WSA2_CDC_DMA_TX_0,
		.stream_name = LPASS_BE_WSA2_CDC_DMA_TX_0,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		/* .no_host_mode = SND_SOC_DAI_LINK_NO_HOST, */
		SND_SOC_DAILINK_REG(wsa2_vi_feedback),
	},
	{
		.name = LPASS_BE_WSA2_CDC_DMA_TX_2,
		.stream_name = LPASS_BE_WSA2_CDC_DMA_TX_2,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		/* .no_host_mode = SND_SOC_DAI_LINK_NO_HOST, */
		SND_SOC_DAILINK_REG(wsa2_cps_feedback),
	},
};

static struct snd_soc_dai_link msm_wsa_wsa2_cdc_dma_be_dai_links[] = {
	/* WSA CDC DMA Backend DAI Links */
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_0,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_wsa2_dma_rx0),
		.init = &msm_int_wsa_init,
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_RX_1,
		.stream_name = LPASS_BE_WSA_CDC_DMA_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_wsa2_dma_rx1),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_1,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(wsa_wsa2_dma_tx1),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_0,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_0,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		/* .no_host_mode = SND_SOC_DAI_LINK_NO_HOST, */
		SND_SOC_DAILINK_REG(wsa_wsa2_vi_feedback),
	},
	{
		.name = LPASS_BE_WSA_CDC_DMA_TX_2,
		.stream_name = LPASS_BE_WSA_CDC_DMA_TX_2,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		/* .no_host_mode = SND_SOC_DAI_LINK_NO_HOST, */
		SND_SOC_DAILINK_REG(wsa_wsa2_cps_feedback),
	},
};

static struct snd_soc_dai_link msm_rx_cdc_dma_be_dai_links[] = {
	/* RX CDC DMA Backend DAI Links */
	{
		.name = LPASS_BE_RX_CDC_DMA_RX_0,
		.stream_name = LPASS_BE_RX_CDC_DMA_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(rx_dma_rx0),
		.init = &msm_rx_tx_codec_init,
	},
	{
		.name = LPASS_BE_RX_CDC_DMA_RX_1,
		.stream_name = LPASS_BE_RX_CDC_DMA_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(rx_dma_rx1),
		.init = &msm_int_wsa881x_init,
	},
	{
		.name = LPASS_BE_RX_CDC_DMA_RX_2,
		.stream_name = LPASS_BE_RX_CDC_DMA_RX_2,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(rx_dma_rx2),
	},
	{
		.name = LPASS_BE_RX_CDC_DMA_RX_3,
		.stream_name = LPASS_BE_RX_CDC_DMA_RX_3,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(rx_dma_rx3),
	},
	{
		.name = LPASS_BE_RX_CDC_DMA_RX_5,
		.stream_name = LPASS_BE_RX_CDC_DMA_RX_5,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(rx_dma_rx5),
	},
};

static struct snd_soc_dai_link msm_tx_cdc_dma_be_dai_links[] = {
	/* TX CDC DMA Backend DAI Links */
	{
		.name = LPASS_BE_TX_CDC_DMA_TX_4,
		.stream_name = LPASS_BE_TX_CDC_DMA_TX_4,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(tx_dma_tx4),
	},
};

static struct snd_soc_dai_link msm_cdc_tx_va_dma_be_dai_links[] = {
	{
		.name = LPASS_BE_TX_CDC_DMA_TX_3,
		.stream_name = LPASS_BE_TX_CDC_DMA_TX_3,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(tx_dma_tx3),
	},
	{
		.name = LPASS_BE_VA_CDC_DMA_TX_0,
		.stream_name = LPASS_BE_VA_CDC_DMA_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(va_dma_tx0),
	},
};

static struct snd_soc_dai_link msm_cdc_qmp_dma_be_dai_links[] = {
	{
		.name = LPASS_BE_TX_CDC_DMA_TX_3,
		.stream_name = LPASS_BE_TX_CDC_DMA_TX_3,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(tx_dma_qmp_normal),
	},
	{
		.name = LPASS_BE_VA_CDC_DMA_TX_0,
		.stream_name = LPASS_BE_VA_CDC_DMA_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(va_dma_qmp_normal),
	},
	{
		.name = LPASS_BE_VA_CDC_DMA_TX_1,
		.stream_name = LPASS_BE_VA_CDC_DMA_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(va_dma_qmp_lp),
	},
	{
		.name = LPASS_BE_TX_CDC_DMA_TX_4,
		.stream_name = LPASS_BE_TX_CDC_DMA_TX_4,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(tx_dma_qmp_tx4),
	},
};

static struct snd_soc_dai_link msm_va_cdc_dma_be_dai_links[] = {
	{
		.name = LPASS_BE_VA_CDC_DMA_TX_1,
		.stream_name = LPASS_BE_VA_CDC_DMA_TX_1,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(va_dma_tx1),
	},
	{
		.name = LPASS_BE_VA_CDC_DMA_TX_2,
		.stream_name = LPASS_BE_VA_CDC_DMA_TX_2,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ignore_suspend = 1,
		.ops = &msm_common_be_ops,
		SND_SOC_DAILINK_REG(va_dma_tx2),
	},
};

/*
 * I2S interface pinctrl mapping
 * ------------------------------------
 * Primary	- pri_mi2s
 * Secondary	- lpi_i2s3
 * Tertiary	- tert_mi2s
 * Quaternary	- quat_mi2s (lpi_i2s0)
 * Quinary	- lpi_i2s1
 * Senary	- lpi_i2s2
 * ------------------------------------
 */
static struct snd_soc_dai_link msm_mi2s_dai_links[] = {
	{
		.name = LPASS_BE_PRI_MI2S_RX,
		.stream_name = LPASS_BE_PRI_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(pri_mi2s_rx),
	},
	{
		.name = LPASS_BE_PRI_MI2S_TX,
		.stream_name = LPASS_BE_PRI_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(pri_mi2s_tx),
	},
	{
		.name = LPASS_BE_SEC_MI2S_RX,
		.stream_name = LPASS_BE_SEC_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sec_mi2s_rx),
	},
	{
		.name = LPASS_BE_SEC_MI2S_TX,
		.stream_name = LPASS_BE_SEC_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sec_mi2s_tx),
	},
	{
		.name = LPASS_BE_TERT_MI2S_RX,
		.stream_name = LPASS_BE_TERT_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(tert_mi2s_rx),
	},
	{
		.name = LPASS_BE_TERT_MI2S_TX,
		.stream_name = LPASS_BE_TERT_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(tert_mi2s_tx),
	},
	{
		.name = LPASS_BE_QUAT_MI2S_RX,
		.stream_name = LPASS_BE_QUAT_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(quat_mi2s_rx),
	},
	{
		.name = LPASS_BE_QUAT_MI2S_TX,
		.stream_name = LPASS_BE_QUAT_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(quat_mi2s_tx),
	},
	{
		.name = LPASS_BE_QUIN_MI2S_RX,
		.stream_name = LPASS_BE_QUIN_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(quin_mi2s_rx),
	},
	{
		.name = LPASS_BE_QUIN_MI2S_TX,
		.stream_name = LPASS_BE_QUIN_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(quin_mi2s_tx),
	},
	{
		.name = LPASS_BE_SEN_MI2S_RX,
		.stream_name = LPASS_BE_SEN_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sen_mi2s_rx),
	},
	{
		.name = LPASS_BE_SEN_MI2S_TX,
		.stream_name = LPASS_BE_SEN_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sen_mi2s_tx),
	},
	{
		.name = LPASS_BE_SEP_MI2S_RX,
		.stream_name = LPASS_BE_SEP_MI2S_RX,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sep_mi2s_rx),
	},
	{
		.name = LPASS_BE_SEP_MI2S_TX,
		.stream_name = LPASS_BE_SEP_MI2S_TX,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sep_mi2s_tx),
	},
};

static struct snd_soc_dai_link msm_tdm_dai_links[] = {
	{
		.name = LPASS_BE_PRI_TDM_RX_0,
		.stream_name = LPASS_BE_PRI_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(pri_tdm_rx_0),
	},
	{
		.name = LPASS_BE_PRI_TDM_TX_0,
		.stream_name = LPASS_BE_PRI_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(pri_tdm_tx_0),
	},
	{
		.name = LPASS_BE_SEC_TDM_RX_0,
		.stream_name = LPASS_BE_SEC_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sec_tdm_rx_0),
	},
	{
		.name = LPASS_BE_SEC_TDM_TX_0,
		.stream_name = LPASS_BE_SEC_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sec_tdm_tx_0),
	},
	{
		.name = LPASS_BE_QUAT_TDM_RX_0,
		.stream_name = LPASS_BE_QUAT_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(quat_tdm_rx_0),
	},
	{
		.name = LPASS_BE_QUAT_TDM_TX_0,
		.stream_name = LPASS_BE_QUAT_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(quat_tdm_tx_0),
	},
	{
		.name = LPASS_BE_QUIN_TDM_RX_0,
		.stream_name = LPASS_BE_QUIN_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(quin_tdm_rx_0),
	},
	{
		.name = LPASS_BE_QUIN_TDM_TX_0,
		.stream_name = LPASS_BE_QUIN_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(quin_tdm_tx_0),
	},
	{
		.name = LPASS_BE_SEP_TDM_RX_0,
		.stream_name = LPASS_BE_SEP_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sep_tdm_rx_0),
	},
	{
		.name = LPASS_BE_SEP_TDM_TX_0,
		.stream_name = LPASS_BE_SEP_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sep_tdm_tx_0),
	},
};


static struct snd_soc_dai_link msm_tdm_sen_dai_links[] = {
	{
		.name = LPASS_BE_TERT_TDM_RX_0,
		.stream_name = LPASS_BE_TERT_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(tert_tdm_rx_0),
	},
	{
		.name = LPASS_BE_TERT_TDM_TX_0,
		.stream_name = LPASS_BE_TERT_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(tert_tdm_tx_0),
	},
	{
		.name = LPASS_BE_SEN_TDM_RX_0,
		.stream_name = LPASS_BE_SEN_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sen_tdm_rx_0),
	},
	{
		.name = LPASS_BE_SEN_TDM_TX_0,
		.stream_name = LPASS_BE_SEN_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sen_tdm_tx_0),
	},
};


static struct snd_soc_dai_link wsa885x_tdm_dai_links[] = {
	{
		.name = LPASS_BE_TERT_TDM_RX_0,
		.stream_name = LPASS_BE_TERT_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sen_tdm_wsa885x_i2c_rx),
	},
	{
		.name = LPASS_BE_TERT_TDM_TX_0,
		.stream_name = LPASS_BE_TERT_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sen_tdm_wsa885x_i2c_tx),
	},
	{
		.name = LPASS_BE_SEN_TDM_RX_0,
		.stream_name = LPASS_BE_SEN_TDM_RX_0,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sen_tdm_wsa885x_i2c_rx),
	},
	{
		.name = LPASS_BE_SEN_TDM_TX_0,
		.stream_name = LPASS_BE_SEN_TDM_TX_0,
		.capture_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(sen_tdm_wsa885x_i2c_tx),
	},
	{
		.name = LPASS_BE_SEN_TDM_RX_1,
		.stream_name = LPASS_BE_SEN_TDM_RX_1,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sen_tdm_wsa885x_i2c_rx_virt_c1),
	},
	{
		.name = LPASS_BE_SEN_TDM_RX_2,
		.stream_name = LPASS_BE_SEN_TDM_RX_2,
		.playback_only = 1,
		.trigger = {SND_SOC_DPCM_TRIGGER_POST,
			SND_SOC_DPCM_TRIGGER_POST},
		.ops = &msm_common_be_ops,
		.ignore_suspend = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(sen_tdm_wsa885x_i2c_rx_virt_c2),
	},
};

enum { CANOE_MAX_DAI_LINKS =
			ARRAY_SIZE(msm_wsa_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_wsa8855_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_wsa2_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_wsa_wsa2_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_rx_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_tx_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_va_cdc_dma_be_dai_links) +
			ARRAY_SIZE(msm_cdc_tx_va_dma_be_dai_links) +
			ARRAY_SIZE(msm_cdc_qmp_dma_be_dai_links) +
			ARRAY_SIZE(ext_disp_be_dai_link) +
			ARRAY_SIZE(msm_common_be_dai_links) +
			ARRAY_SIZE(msm_wcn_be_dai_links) +
			ARRAY_SIZE(msm_wcn_be_dai_links_ext) +
			ARRAY_SIZE(msm_wcn_fm_be_dai_links_ext) +
			ARRAY_SIZE(msm_wcn_btfm_slim_be_dai_links)+
			ARRAY_SIZE(msm_swr_haptics_be_dai_links) +
			ARRAY_SIZE(msm_mi2s_dai_links) +
			ARRAY_SIZE(msm_tdm_dai_links) +
			ARRAY_SIZE(msm_tdm_sen_dai_links) +
			ARRAY_SIZE(wsa885x_tdm_dai_links) };


/*
 * Myron has three TFA codecs on primary TDM RX and primary TDM VI feedback.
 * This is an explicit qualification option, not an automatic board probe.
 * Firmware/revision and the complete runtime module closure must be reviewed
 * before enabling it. No mixer, clock, calibration or amplifier write here.
 */
static bool myron_tfa_links;
module_param(myron_tfa_links, bool, 0444);
MODULE_PARM_DESC(myron_tfa_links, "Opt in to Myron three-codec primary TDM links");

static void msm_audio_put_node(void *node)
{
	of_node_put(node);
}

/* Keep every parsed phandle alive until the card (including its last
 * deferred probe) has been released. Do not change the DAI templates. */
static struct device_node *msm_audio_parse_phandle(struct device *dev,
						    const char *prop, int index)
{
	struct device_node *np = of_parse_phandle(dev->of_node, prop, index);
	int ret;

	if (!np)
		return NULL;
	ret = devm_add_action_or_reset(dev, msm_audio_put_node, np);
	return ret ? ERR_PTR(ret) : np;
}

static int myron_tfa_configure_links(struct snd_soc_card *card)
{
	struct snd_soc_dai_link_component *codecs;
	struct snd_soc_dai_link *rx = NULL, *tx = NULL;
	struct device_node *node;
	struct i2c_client *client;
	unsigned int seen = 0;
	u32 address;
	int i, index, adapter = -1, ret;

	if (!myron_tfa_links)
		return 0;
	if (!of_device_is_compatible(card->dev->of_node, "qcom,canoe-asoc-snd"))
		return -ENODEV;
	for (i = 0; i < card->num_links; i++) {
		if (!strcmp(card->dai_link[i].name, LPASS_BE_PRI_TDM_RX_0)) {
			if (rx)
				return -EINVAL;
			rx = &card->dai_link[i];
		}
		if (!strcmp(card->dai_link[i].name, LPASS_BE_PRI_TDM_TX_0)) {
			if (tx)
				return -EINVAL;
			tx = &card->dai_link[i];
		}
	}
	if (!rx || !tx)
		return -EINVAL;
	codecs = devm_kcalloc(card->dev, 3, sizeof(*codecs), GFP_KERNEL);
	if (!codecs)
		return -ENOMEM;
	for_each_compatible_node(node, NULL, "tfa,tfa98xx") {
		if (!of_device_is_available(node))
			continue;
		ret = of_property_read_u32(node, "reg", &address);
		if (ret || address < 0x34 || address > 0x36) {
			ret = -EINVAL;
			goto put_node;
		}
		index = address - 0x34;
		if (seen & BIT(index)) {
			ret = -EINVAL;
			goto put_node;
		}
		client = of_find_i2c_device_by_node(node);
		if (!client) {
			ret = -EPROBE_DEFER;
			goto put_node;
		}
		if (client->addr != address ||
		    (adapter >= 0 && client->adapter->nr != adapter)) {
			put_device(&client->dev);
			ret = -EINVAL;
			goto put_node;
		}
		adapter = client->adapter->nr;
		codecs[index].dai_name = devm_kasprintf(card->dev, GFP_KERNEL,
				"tfa98xx-aif-%x-%x", adapter, address);
		put_device(&client->dev);
		if (!codecs[index].dai_name) {
			ret = -ENOMEM;
			goto put_node;
		}
		codecs[index].of_node = of_node_get(node);
		ret = devm_add_action_or_reset(card->dev, msm_audio_put_node,
					      codecs[index].of_node);
		if (ret)
			goto put_node;
		seen |= BIT(index);
	}
	if (seen != (BIT(0) | BIT(1) | BIT(2)))
		return -ENODEV;
	/* Commit both links only after all three codec identities are present. */
	tx->codecs = devm_kmemdup(card->dev, codecs, 3 * sizeof(*codecs),
				 GFP_KERNEL);
	if (!tx->codecs)
		return -ENOMEM;
	rx->codecs = codecs;
	rx->num_codecs = 3;
	tx->num_codecs = 3;
	return 0;

put_node:
	of_node_put(node);
	return ret;
}

/* Multi-codec DT links enumerate alternative codecs. Select their actual DT
 * nodes, not absent variants. A completely name-based link (BTFM, display,
 * or dummy) must remain intact so ASoC can wait for its real provider. */
static int msm_resolve_link_codecs(struct device *dev,
				    struct snd_soc_dai_link *link)
{
	struct snd_soc_dai_link_component *codec;
	struct device_node *np;
	unsigned int i, selected = 0;
	bool dt_link = false;
	int index;

	for (i = 0; i < link->num_codecs; i++) {
		codec = &link->codecs[i];
		if (!codec->of_node && codec->name) {
			index = of_property_match_string(dev->of_node,
					"asoc-codec-names", codec->name);
			if (index >= 0) {
				np = msm_audio_parse_phandle(dev, "asoc-codec", index);
				if (IS_ERR(np))
					return PTR_ERR(np);
				if (!np)
					return -EINVAL;
				codec->of_node = np;
				codec->name = NULL;
			}
		}
		dt_link |= !!codec->of_node;
	}

	if (!dt_link)
		return 0;

	for (i = 0; i < link->num_codecs; i++) {
		codec = &link->codecs[i];
		if (!codec->of_node || !of_device_is_available(codec->of_node))
			continue;
		link->codecs[selected++] = *codec;
	}
	if (!selected)
		return -ENODEV;
	link->num_codecs = selected;
	return 0;
}

static int msm_populate_dai_link_component_of_node(struct snd_soc_card *card)
{
	struct snd_soc_dai_link *link;
	int i, ret;

	for (i = 0; i < card->num_links; i++) {
		link = &card->dai_link[i];
		if (!link->init)
			link->init = msm_common_dai_link_init;
		ret = msm_resolve_link_codecs(card->dev, link);
		if (ret)
			return dev_err_probe(card->dev, ret,
					     "resolve codecs for %s\n", link->name);
	}
	return 0;
}

static int msm_audrx_stub_init(struct snd_soc_pcm_runtime *rtd)
{
	return 0;
}

static int msm_snd_stub_hw_params(struct snd_pcm_substream *substream,
			     struct snd_pcm_hw_params *params)
{
	return 0;
}

static struct snd_soc_ops msm_stub_be_ops = {
	.hw_params = msm_snd_stub_hw_params,
};

static struct snd_soc_dai_link msm_stub_be_dai_links[] = {
	/* Backend DAI Links */
	{
		.name = LPASS_BE_PRI_AUXPCM_RX,
		.stream_name = LPASS_BE_PRI_AUXPCM_RX,
		.playback_only = 1,
		.init = &msm_audrx_stub_init,
		.ignore_pmdown_time = 1,
		.ignore_suspend = 1,
		.ops = &msm_stub_be_ops,
		SND_SOC_DAILINK_REG(auxpcm_rx),
	},
	{
		.name = LPASS_BE_PRI_AUXPCM_TX,
		.stream_name = LPASS_BE_PRI_AUXPCM_TX,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &msm_stub_be_ops,
		SND_SOC_DAILINK_REG(auxpcm_tx),
	},
};

static const struct of_device_id canoe_asoc_machine_of_match[]  = {
	{ .compatible = "qcom,canoe-asoc-snd",
	  .data = "codec"},
	{ .compatible = "qcom,canoe-asoc-snd-stub",
	  .data = "stub_codec"},
	{},
};

static int msm_snd_card_late_probe(struct snd_soc_card *card)
{
	struct snd_soc_component *component = NULL;
	struct snd_soc_pcm_runtime *rtd;
	struct msm_asoc_mach_data *pdata;
	int ret = 0;
	void *mbhc_calibration;
	char wcd_name[20];

	pdata = snd_soc_card_get_drvdata(card);
	if (!pdata)
		return -EINVAL;

	if (pdata->wcd_disabled)
		return 0;

	rtd = snd_soc_get_pcm_runtime(card, &card->dai_link[0]);
	if (!rtd) {
		dev_err(card->dev,
			"%s: snd_soc_get_pcm_runtime for %s failed!\n",
			__func__, card->dai_link[0].name);
		return -EINVAL;
	}

	if (pdata->wcd_used == WCD9378_DEV_INDEX)
		strscpy(wcd_name, WCD9378_DRV_NAME, sizeof(WCD9378_DRV_NAME));
	else if (pdata->wcd_used == WCD937X_DEV_INDEX)
		strscpy(wcd_name, WCD937X_DRV_NAME, sizeof(WCD937X_DRV_NAME));
	else
		strscpy(wcd_name, WCD939X_DRV_NAME, sizeof(WCD939X_DRV_NAME));
	component = snd_soc_rtdcom_lookup(rtd, wcd_name);
	if (!component) {
		pr_err("%s component is NULL\n", __func__);
		return -EINVAL;
	}

	mbhc_calibration = def_wcd_mbhc_cal();
	if (!mbhc_calibration)
		return -ENOMEM;
	wcd_mbhc_cfg.calibration = mbhc_calibration;

#if IS_ENABLED(CONFIG_QCOM_WCD_USBSS_I2C)
	if (of_find_property(card->dev->of_node,
				"qcom,usbss-hsj-connect-enabled", NULL))
		wcd_mbhc_cfg.usbss_hsj_connect_enable = true;
#endif

	switch (pdata->wcd_used) {
	case WCD9378_DEV_INDEX:
		ret = wcd9378_mbhc_hs_detect(component, &wcd_mbhc_cfg);
		break;
	case WCD939X_DEV_INDEX:
		ret = wcd939x_mbhc_hs_detect(component, &wcd_mbhc_cfg);
		break;
	case WCD937X_DEV_INDEX:
		ret = wcd937x_mbhc_hs_detect(component, &wcd_mbhc_cfg);
		break;
	default:
		return -EINVAL;
	}
	if (ret) {
		dev_err(component->dev, "%s: mbhc hs detect failed, err:%d\n",
			__func__, ret);
		goto err_hs_detect;
	}
	return 0;

err_hs_detect:
	kfree(mbhc_calibration);
	return ret;
}

static int msm_audio_clone_link_components(struct device *dev,
					   struct snd_soc_dai_link *link)
{
	if (link->num_cpus) {
		link->cpus = devm_kmemdup(dev, link->cpus,
			link->num_cpus * sizeof(*link->cpus), GFP_KERNEL);
		if (!link->cpus)
			return -ENOMEM;
	}
	if (link->num_codecs) {
		link->codecs = devm_kmemdup(dev, link->codecs,
			link->num_codecs * sizeof(*link->codecs), GFP_KERNEL);
		if (!link->codecs)
			return -ENOMEM;
	}
	if (link->num_platforms) {
		link->platforms = devm_kmemdup(dev, link->platforms,
			link->num_platforms * sizeof(*link->platforms), GFP_KERNEL);
		if (!link->platforms)
			return -ENOMEM;
	}
	return 0;
}

static struct snd_soc_card *populate_snd_card_dailinks(struct device *dev, int wsa_max_devs)
{
	struct snd_soc_card *card;
	struct snd_soc_dai_link *msm_canoe_dai_links;
	struct snd_soc_dai_link *dailink = NULL;
	int total_links = 0;
	int rc = 0, i;
	u32 val = 0;
	const struct of_device_id *match;

	match = of_match_node(canoe_asoc_machine_of_match, dev->of_node);
	if (!match) {
		dev_err_ratelimited(dev, "%s: No DT match found for sound card\n",
			__func__);
		return ERR_PTR(-ENODEV);
	}
	card = devm_kzalloc(dev, sizeof(*card), GFP_KERNEL);
	if (!card)
		return ERR_PTR(-ENOMEM);

	if (!strcmp(match->data, "codec")) {
		msm_canoe_dai_links = devm_kcalloc(dev, CANOE_MAX_DAI_LINKS,
						  sizeof(*dailink), GFP_KERNEL);
		if (!msm_canoe_dai_links)
			return ERR_PTR(-ENOMEM);

		/* late probe uses dai link at index '0' to get wcd component */
		memcpy(msm_canoe_dai_links + total_links,
		       msm_rx_cdc_dma_be_dai_links,
		       sizeof(msm_rx_cdc_dma_be_dai_links));
		total_links +=
			ARRAY_SIZE(msm_rx_cdc_dma_be_dai_links);

		switch (wsa_max_devs) {
		case MONO_SPEAKER:
		case STEREO_SPEAKER:
		if (of_find_property(dev->of_node,
				"qcom,wsa8855-supported", NULL)) {
			dev_dbg(dev, "%s(): WSA8855 support present\n",
				__func__);
			memcpy(msm_canoe_dai_links + total_links,
			       msm_wsa8855_cdc_dma_be_dai_links,
			       sizeof(msm_wsa8855_cdc_dma_be_dai_links));
			total_links += ARRAY_SIZE(msm_wsa8855_cdc_dma_be_dai_links);
		} else {
			memcpy(msm_canoe_dai_links + total_links,
			       msm_wsa_cdc_dma_be_dai_links,
			       sizeof(msm_wsa_cdc_dma_be_dai_links));
			total_links += ARRAY_SIZE(msm_wsa_cdc_dma_be_dai_links);
		}
			break;
		case QUAD_SPEAKER:
			if (of_find_property(dev->of_node,
					"qcom,dedicated-wsa2", NULL)) {
				memcpy(msm_canoe_dai_links + total_links,
					msm_wsa_cdc_dma_be_dai_links,
					sizeof(msm_wsa_cdc_dma_be_dai_links));
				total_links += ARRAY_SIZE(msm_wsa_cdc_dma_be_dai_links);

				memcpy(msm_canoe_dai_links + total_links,
					msm_wsa2_cdc_dma_be_dai_links,
					sizeof(msm_wsa2_cdc_dma_be_dai_links));
				total_links += ARRAY_SIZE(msm_wsa2_cdc_dma_be_dai_links);
			} else {
				memcpy(msm_canoe_dai_links + total_links,
					msm_wsa2_cdc_dma_be_dai_links,
					sizeof(msm_wsa2_cdc_dma_be_dai_links));
				total_links += ARRAY_SIZE(msm_wsa2_cdc_dma_be_dai_links);

				memcpy(msm_canoe_dai_links + total_links,
					msm_wsa_wsa2_cdc_dma_be_dai_links,
					sizeof(msm_wsa_wsa2_cdc_dma_be_dai_links));
				total_links += ARRAY_SIZE(msm_wsa_wsa2_cdc_dma_be_dai_links);
			}
			break;
		default:
			dev_dbg(dev,
				"%s: Unexpected number of WSAs, wsa_max_devs: %d\n",
				__func__, wsa_max_devs);
			break;
		}

		memcpy(msm_canoe_dai_links + total_links,
		       msm_common_be_dai_links,
		       sizeof(msm_common_be_dai_links));
		total_links += ARRAY_SIZE(msm_common_be_dai_links);

		rc = of_property_read_u32(dev->of_node,
				"qcom,mi2s-audio-intf", &val);
		if (!rc && val) {
			memcpy(msm_canoe_dai_links + total_links,
					msm_mi2s_dai_links,
					sizeof(msm_mi2s_dai_links));
			total_links += ARRAY_SIZE(msm_mi2s_dai_links);
		}

		rc = of_property_read_u32(dev->of_node,
				"qcom,tdm-audio-intf", &val);
		if (!rc && val) {
			memcpy(msm_canoe_dai_links + total_links,
					msm_tdm_dai_links,
					sizeof(msm_tdm_dai_links));
			total_links += ARRAY_SIZE(msm_tdm_dai_links);
		}

		rc = of_property_read_u32(dev->of_node,
				"qcom,wsa885x-tdm", &val);
		if (!rc && val) {
			memcpy(msm_canoe_dai_links + total_links,
					wsa885x_tdm_dai_links,
					sizeof(wsa885x_tdm_dai_links));
			total_links += ARRAY_SIZE(wsa885x_tdm_dai_links);
		}

		if (rc) {
			memcpy(msm_canoe_dai_links + total_links,
					msm_tdm_sen_dai_links,
					sizeof(msm_tdm_sen_dai_links));
			total_links += ARRAY_SIZE(msm_tdm_sen_dai_links);
		}

		rc = of_property_read_u32(dev->of_node,
					   "qcom,ext-disp-audio-rx", &val);
		if (!rc && val) {
			u32 display_part;

			if (!qcom_socinfo_part_word(PART_DISPLAY, false, &display_part) &&
			    !(display_part & BIT(0))) {
				dev_dbg(dev, "%s(): ext disp audio support present\n",
					__func__);
				memcpy(msm_canoe_dai_links + total_links,
					ext_disp_be_dai_link,
						sizeof(ext_disp_be_dai_link));
				total_links += ARRAY_SIZE(ext_disp_be_dai_link);
			}
		}

		rc = of_property_read_u32(dev->of_node, "qcom,wcn-bt", &val);
		if (!rc && val) {
			dev_dbg(dev, "%s(): WCN BT support present\n",
				__func__);
			memcpy(msm_canoe_dai_links + total_links,
			       msm_wcn_be_dai_links,
			       sizeof(msm_wcn_be_dai_links));
			total_links += ARRAY_SIZE(msm_wcn_be_dai_links);
		}
		rc = of_property_read_u32(dev->of_node, "qcom,wcn-bt-ext", &val);
		if (!rc && val) {
			dev_dbg(dev, "%s(): WCN BT EXT support present\n",
				__func__);
			memcpy(msm_canoe_dai_links + total_links,
			       msm_wcn_be_dai_links_ext,
			       sizeof(msm_wcn_be_dai_links_ext));
			total_links += ARRAY_SIZE(msm_wcn_be_dai_links_ext);
		}
		rc = of_property_read_u32(dev->of_node, "qcom,wcn-fm", &val);
		if (!rc && val) {
			dev_dbg(dev, "%s(): WCN FMsupport present\n",
				__func__);
			memcpy(msm_canoe_dai_links + total_links,
			       msm_wcn_fm_be_dai_links_ext,
			       sizeof(msm_wcn_fm_be_dai_links_ext));
			total_links += ARRAY_SIZE(msm_wcn_fm_be_dai_links_ext);
		}
		rc = of_property_read_u32(dev->of_node, "qcom,wcn-btfm-slim", &val);
		if (!rc && val) {
			dev_dbg(dev, "%s(): WCN BT FM Non-CP Slimbus support present\n",
				__func__);
			memcpy(msm_canoe_dai_links + total_links,
				msm_wcn_btfm_slim_be_dai_links,
				sizeof(msm_wcn_btfm_slim_be_dai_links));
			total_links += ARRAY_SIZE(msm_wcn_btfm_slim_be_dai_links);
		}
		rc = of_property_read_u32(dev->of_node, "qcom,qmp-mic", &val);
		if (!rc && val) {
			dev_dbg(dev, "%s(): QMP MIC support present\n",
				__func__);
			memcpy(msm_canoe_dai_links + total_links,
			       msm_cdc_qmp_dma_be_dai_links,
			       sizeof(msm_cdc_qmp_dma_be_dai_links));
			total_links += ARRAY_SIZE(msm_cdc_qmp_dma_be_dai_links);
		} else {
			memcpy(msm_canoe_dai_links + total_links,
			       msm_cdc_tx_va_dma_be_dai_links,
			       sizeof(msm_cdc_tx_va_dma_be_dai_links));
			total_links += ARRAY_SIZE(msm_cdc_tx_va_dma_be_dai_links);
			memcpy(msm_canoe_dai_links + total_links,
			       msm_tx_cdc_dma_be_dai_links,
			       sizeof(msm_tx_cdc_dma_be_dai_links));
			total_links += ARRAY_SIZE(msm_tx_cdc_dma_be_dai_links);
			memcpy(msm_canoe_dai_links + total_links,
				msm_va_cdc_dma_be_dai_links,
				sizeof(msm_va_cdc_dma_be_dai_links));
			total_links += ARRAY_SIZE(msm_va_cdc_dma_be_dai_links);
		}

		if (of_find_property(dev->of_node, "swr-haptics-unsupported",
			NULL)) {
			dev_dbg(dev, "%s(): swr haptics support not present\n", __func__);
		} else {
			memcpy(msm_canoe_dai_links + total_links,
					msm_swr_haptics_be_dai_links,
					sizeof(msm_swr_haptics_be_dai_links));
			total_links += ARRAY_SIZE(msm_swr_haptics_be_dai_links);

			if (wsa_max_devs != QUAD_SPEAKER) {
				if (of_find_property(dev->of_node, "qcom,dedicated-wsa2",
					NULL)) {
					memcpy(msm_canoe_dai_links + total_links,
					msm_wsa2_cdc_dma_be_dai_links,
					sizeof(msm_wsa2_cdc_dma_be_dai_links));
					total_links += ARRAY_SIZE(msm_wsa2_cdc_dma_be_dai_links);
				} else {
					dev_err_ratelimited(dev, "%s:Unable to active haptics path\n",
						__func__);
				}
			}
		}

		dailink = msm_canoe_dai_links;
	} else if(!strcmp(match->data, "stub_codec")) {
		card->name = "canoe-stub-snd-card";
		dailink = devm_kmemdup(dev, msm_stub_be_dai_links,
				     sizeof(msm_stub_be_dai_links), GFP_KERNEL);
		if (!dailink)
			return ERR_PTR(-ENOMEM);
		total_links = ARRAY_SIZE(msm_stub_be_dai_links);
	} else {
		return ERR_PTR(-ENODEV);
	}

	/* SND_SOC_DAILINK_REG points to file-scope component arrays. The
	 * core and phandle resolver may modify them. Every probe must use a
	 * private copy, including after -EPROBE_DEFER. */
	for (i = 0; i < total_links; i++) {
		rc = msm_audio_clone_link_components(dev, &dailink[i]);
		if (rc)
			return ERR_PTR(rc);
	}
	card->dai_link = dailink;
	card->num_links = total_links;
	if (!strcmp(match->data, "codec"))
		card->late_probe = msm_snd_card_late_probe;

	return card;
}

static int msm_int_wsa883x_init(struct snd_soc_pcm_runtime *rtd)
{
	u8 spkleft_ports[WSA883X_MAX_SWR_PORTS] = {0, 1, 2, 3};
	u8 spkright_ports[WSA883X_MAX_SWR_PORTS] = {0, 1, 2, 3};
	u8 spkleft_port_types[WSA883X_MAX_SWR_PORTS] = {SPKR_L, SPKR_L_COMP,
		SPKR_L_BOOST, SPKR_L_VI};
	u8 spkright_port_types[WSA883X_MAX_SWR_PORTS] = {SPKR_R, SPKR_R_COMP,
		SPKR_R_BOOST, SPKR_R_VI};
	unsigned int ch_rate[WSA883X_MAX_SWR_PORTS] = {SWR_CLK_RATE_2P4MHZ, SWR_CLK_RATE_0P6MHZ,
		SWR_CLK_RATE_0P3MHZ, SWR_CLK_RATE_1P2MHZ};
	unsigned int ch_mask[WSA883X_MAX_SWR_PORTS] = {0x1, 0xF, 0x3, 0x3};
	struct snd_soc_component *component = NULL;
	struct msm_asoc_mach_data *pdata =
		snd_soc_card_get_drvdata(rtd->card);

	if (pdata->wsa_max_devs > 0) {
		component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.1");
		if (!component) {
			pr_err("%s: wsa-codec.1 component is NULL\n", __func__);
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.2");
			if (!component) {
				pr_err("%s: wsa-codec.2 component is NULL\n", __func__);
				return -EINVAL;
			}
			wsa883x_set_channel_map(component, &spkright_ports[0],
					WSA883X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkright_port_types[0]);

			wsa883x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		} else {

			wsa883x_set_channel_map(component, &spkleft_ports[0],
					WSA883X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkleft_port_types[0]);

			wsa883x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		}
	}

	/* If current platform has more than one WSA */
	if (pdata->wsa_max_devs > 1) {
		component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.2");
		if (!component) {
			pr_err("%s: wsa-codec.2 component is NULL\n", __func__);
			return -EINVAL;
		}

		wsa883x_set_channel_map(component, &spkright_ports[0],
				WSA883X_MAX_SWR_PORTS, &ch_mask[0],
				&ch_rate[0], &spkright_port_types[0]);

		wsa883x_codec_info_create_codec_entry(pdata->codec_root,
				component);
	}

	if (!pdata->dedicated_wsa2) {
		if (pdata->wsa_max_devs > 2) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.3");
			if (!component) {
				pr_err("%s: wsa-codec.3 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa883x_set_channel_map(component, &spkleft_ports[0],
					WSA883X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkleft_port_types[0]);

			wsa883x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		}

		if (pdata->wsa_max_devs > 3) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.4");
			if (!component) {
				pr_err("%s: wsa-codec.4 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa883x_set_channel_map(component, &spkright_ports[0],
					WSA883X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkright_port_types[0]);

			wsa883x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		}
	}
	msm_common_dai_link_init(rtd);

	return 0;
}

static int msm_int_wsa884x_init(struct snd_soc_pcm_runtime *rtd)
{
	u8 spkleft_ports[WSA884X_MAX_SWR_PORTS] = {0, 1, 2, 3, 4, 5};
	u8 spkright_ports[WSA884X_MAX_SWR_PORTS] = {0, 1, 2, 3, 4, 5};
	u8 spkleft_port_types[WSA884X_MAX_SWR_PORTS] = {SPKR_L, SPKR_L_COMP,
						SPKR_L_BOOST, PBR, SPKR_L_VI, CPS};
	u8 spkright_port_types[WSA884X_MAX_SWR_PORTS] = {SPKR_R, SPKR_R_COMP,
						SPKR_R_BOOST, PBR, SPKR_R_VI, CPS};
	unsigned int ch_rate[WSA884X_MAX_SWR_PORTS] = {SWR_CLK_RATE_2P4MHZ, SWR_CLK_RATE_0P6MHZ,
							SWR_CLK_RATE_0P3MHZ, SWR_CLK_RATE_48KHZ,
							SWR_CLK_RATE_1P2MHZ, SWR_CLK_RATE_24KHZ};
	unsigned int ch_mask[WSA884X_MAX_SWR_PORTS] = {0x1, 0xF, 0x3, 0x1, 0x3, 0x3};


	struct snd_soc_component *component = NULL;
	struct msm_asoc_mach_data *pdata =
				snd_soc_card_get_drvdata(rtd->card);

	if (pdata->wsa_max_devs > 0) {
		component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.1");
		if (!component) {
			pr_err("%s: wsa-codec.1 component is NULL\n", __func__);
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.2");
			if (!component) {
				pr_err("%s: wsa-codec.2 component is NULL\n", __func__);
				return -EINVAL;
			}
			wsa884x_set_channel_map(component, &spkright_ports[0],
					WSA884X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkright_port_types[0]);

			wsa884x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		} else {
			wsa884x_set_channel_map(component, &spkleft_ports[0],
				WSA884X_MAX_SWR_PORTS, &ch_mask[0],
				&ch_rate[0], &spkleft_port_types[0]);

			wsa884x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		}
	}

	/* If current platform has more than one WSA */
	if (pdata->wsa_max_devs > 1) {
		component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.2");
		if (!component) {
			pr_err("%s: wsa-codec.2 component is NULL\n", __func__);
			return -EINVAL;
		}

		wsa884x_set_channel_map(component, &spkright_ports[0],
			WSA884X_MAX_SWR_PORTS, &ch_mask[0],
			&ch_rate[0], &spkright_port_types[0]);

		wsa884x_codec_info_create_codec_entry(pdata->codec_root,
			component);
	}

	if (!pdata->dedicated_wsa2) {
		if (pdata->wsa_max_devs > 2) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.3");
			if (!component) {
				pr_err("%s: wsa-codec.3 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa884x_set_channel_map(component, &spkleft_ports[0],
				WSA884X_MAX_SWR_PORTS, &ch_mask[0],
				&ch_rate[0], &spkleft_port_types[0]);

			wsa884x_codec_info_create_codec_entry(pdata->codec_root,
				component);
		}

		if (pdata->wsa_max_devs > 3) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.4");
			if (!component) {
				pr_err("%s: wsa-codec.4 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa884x_set_channel_map(component, &spkright_ports[0],
				WSA884X_MAX_SWR_PORTS, &ch_mask[0],
				&ch_rate[0], &spkright_port_types[0]);

			wsa884x_codec_info_create_codec_entry(pdata->codec_root,
				component);
		}
	}

	msm_common_dai_link_init(rtd);

	return 0;
}

static int msm_int_wsa881x_init(struct snd_soc_pcm_runtime *rtd)
{
	struct msm_asoc_mach_data *pdata =
		snd_soc_card_get_drvdata(rtd->card);

	if (pdata->wsa_max_devs == 0)
		pr_info("%s: WSA is not enabled\n", __func__);

	msm_common_dai_link_init(rtd);

	return 0;

}

static int msm_int_wsa_init(struct snd_soc_pcm_runtime *rtd)
{
	struct snd_soc_component *lpass_cdc_component = NULL;
	int ret = 0;

	lpass_cdc_component = snd_soc_rtdcom_lookup(rtd, "lpass-cdc");
	if (!lpass_cdc_component) {
		pr_err("%s: could not find component for lpass-cdc\n",
			__func__);
		return ret;
	}

	if (strnstr(rtd->card->name, "wsa883x", strlen(rtd->card->name))) {
		if (strnstr(rtd->card->name, "ravelin", strlen(rtd->card->name)) ||
			strnstr(rtd->card->name, "bourtzi", strlen(rtd->card->name))) {
			lpass_cdc_set_port_map(lpass_cdc_component,
				ARRAY_SIZE(sm_wsa_port_map_legacy),
				sm_wsa_port_map_legacy);
		} else {
			lpass_cdc_set_port_map(lpass_cdc_component,
				ARRAY_SIZE(sm_wsa_port_map), sm_wsa_port_map);
		}
		return msm_int_wsa883x_init(rtd);
	} else if (strstr(rtd->card->name, "wsa884x")) {
		lpass_cdc_set_port_map(lpass_cdc_component,
			ARRAY_SIZE(sm_wsa_port_map), sm_wsa_port_map);
		return msm_int_wsa884x_init(rtd);
	}

	lpass_cdc_set_port_map(lpass_cdc_component,
		ARRAY_SIZE(sm_wsa8855_port_map), sm_wsa8855_port_map);
	return msm_common_dai_link_init(rtd);
}

static int msm_int_wsa883x_2_init(struct snd_soc_pcm_runtime *rtd)
{
	u8 spkleft_ports[WSA883X_MAX_SWR_PORTS] = {0, 1, 2, 3};
	u8 spkright_ports[WSA883X_MAX_SWR_PORTS] = {0, 1, 2, 3};
	u8 spkleft_port_types[WSA883X_MAX_SWR_PORTS] = {SPKR_L, SPKR_L_COMP,
							SPKR_L_BOOST, SPKR_L_VI};
	u8 spkright_port_types[WSA883X_MAX_SWR_PORTS] = {SPKR_R, SPKR_R_COMP,
							SPKR_R_BOOST, SPKR_R_VI};
	unsigned int ch_rate[WSA883X_MAX_SWR_PORTS] = {SWR_CLK_RATE_2P4MHZ, SWR_CLK_RATE_0P6MHZ,
						SWR_CLK_RATE_0P3MHZ, SWR_CLK_RATE_1P2MHZ};
	unsigned int ch_mask[WSA883X_MAX_SWR_PORTS] = {0x1, 0xF, 0x3, 0x3};
	struct snd_soc_component *component = NULL;
	struct msm_asoc_mach_data *pdata =
			snd_soc_card_get_drvdata(rtd->card);

	if (pdata->dedicated_wsa2) {
		if (pdata->wsa_max_devs > 2) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.3");
			if (!component) {
				pr_err("%s: wsa-codec.3 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa883x_set_channel_map(component, &spkleft_ports[0],
					WSA883X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkleft_port_types[0]);

			wsa883x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		}

		if (pdata->wsa_max_devs > 3) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.4");
			if (!component) {
				pr_err("%s: wsa-codec.4 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa883x_set_channel_map(component, &spkright_ports[0],
					WSA883X_MAX_SWR_PORTS, &ch_mask[0],
					&ch_rate[0], &spkright_port_types[0]);

			wsa883x_codec_info_create_codec_entry(pdata->codec_root,
					component);
		}

		msm_common_dai_link_init(rtd);
	}

	return 0;
}

static int msm_int_wsa884x_2_init(struct snd_soc_pcm_runtime *rtd)
{
	u8 spkleft_ports[WSA884X_MAX_SWR_PORTS] = {0, 1, 2, 3, 4, 5};
	u8 spkright_ports[WSA884X_MAX_SWR_PORTS] = {0, 1, 2, 3, 4, 5};
	u8 spkleft_port_types[WSA884X_MAX_SWR_PORTS] = {SPKR_L, SPKR_L_COMP,
						SPKR_L_BOOST, PBR, SPKR_L_VI, CPS};
	u8 spkright_port_types[WSA884X_MAX_SWR_PORTS] = {SPKR_R, SPKR_R_COMP,
						SPKR_R_BOOST, PBR, SPKR_R_VI, CPS};
	unsigned int ch_rate[WSA884X_MAX_SWR_PORTS] = {SWR_CLK_RATE_2P4MHZ, SWR_CLK_RATE_0P6MHZ,
							SWR_CLK_RATE_0P3MHZ, SWR_CLK_RATE_48KHZ,
							SWR_CLK_RATE_1P2MHZ, SWR_CLK_RATE_24KHZ};
	unsigned int ch_mask[WSA884X_MAX_SWR_PORTS] = {0x1, 0xF, 0x3, 0x1, 0x3, 0x3};


	struct snd_soc_component *component = NULL;
	struct msm_asoc_mach_data *pdata =
				snd_soc_card_get_drvdata(rtd->card);

	if (pdata->dedicated_wsa2) {
		if (pdata->wsa_max_devs > 2) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.3");
			if (!component) {
				pr_err("%s: wsa-codec.3 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa884x_set_channel_map(component, &spkleft_ports[0],
				WSA884X_MAX_SWR_PORTS, &ch_mask[0],
				&ch_rate[0], &spkleft_port_types[0]);

			wsa884x_codec_info_create_codec_entry(pdata->codec_root,
				component);
		}

		if (pdata->wsa_max_devs > 3) {
			component = snd_soc_rtdcom_lookup(rtd, "wsa-codec.4");
			if (!component) {
				pr_err("%s: wsa-codec.4 component is NULL\n", __func__);
				return -EINVAL;
			}

			wsa884x_set_channel_map(component, &spkright_ports[0],
				WSA884X_MAX_SWR_PORTS, &ch_mask[0],
				&ch_rate[0], &spkright_port_types[0]);

			wsa884x_codec_info_create_codec_entry(pdata->codec_root,
				component);
		}

		msm_common_dai_link_init(rtd);
	}

	return 0;
}

static int msm_int_wsa2_init(struct snd_soc_pcm_runtime *rtd)
{

	struct snd_soc_component *lpass_cdc_component = NULL;
	int ret = 0;

	lpass_cdc_component = snd_soc_rtdcom_lookup(rtd, "lpass-cdc");
	if (!lpass_cdc_component) {
		pr_err("%s: could not find component for lpass-cdc\n",
				__func__);
		return ret;
	}

	/* update wsa2 swr port param */
	lpass_cdc_set_port_map(lpass_cdc_component, ARRAY_SIZE(sm_wsa2_port_map),
			sm_wsa2_port_map);

	if (strstr(rtd->card->name, "wsa883x"))
		return msm_int_wsa883x_2_init(rtd);

	return msm_int_wsa884x_2_init(rtd);
}

static int msm_rx_tx_codec_init(struct snd_soc_pcm_runtime *rtd)
{
	int codec_variant = -1;
	struct snd_soc_component *component = NULL;
	struct snd_soc_component *lpass_cdc_component = NULL;
	struct snd_soc_dapm_context *dapm = NULL;
	struct snd_info_entry *entry = NULL;
	struct snd_card *card = NULL;
	struct msm_asoc_mach_data *pdata =
				snd_soc_card_get_drvdata(rtd->card);
	int ret = 0;

	lpass_cdc_component = snd_soc_rtdcom_lookup(rtd, "lpass-cdc");
	if (!lpass_cdc_component) {
		pr_err("%s: could not find component for lpass-cdc\n",
			__func__);
		return ret;
	}

	dapm = snd_soc_component_get_dapm(lpass_cdc_component);

	snd_soc_dapm_new_controls(dapm, msm_int_dapm_widgets,
				ARRAY_SIZE(msm_int_dapm_widgets));

	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic0");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic1");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic2");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic3");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic4");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic5");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic6");
	snd_soc_dapm_ignore_suspend(dapm, "Digital Mic7");

	snd_soc_dapm_ignore_suspend(dapm, "Analog Mic1");
	snd_soc_dapm_ignore_suspend(dapm, "Analog Mic2");
	snd_soc_dapm_ignore_suspend(dapm, "Analog Mic3");
	snd_soc_dapm_ignore_suspend(dapm, "Analog Mic4");
	snd_soc_dapm_ignore_suspend(dapm, "Analog Mic5");

	if (!pdata->wcd_disabled) {
		if (strnstr(rtd->card->name, "ravelin", strlen(rtd->card->name)) ||
			strnstr(rtd->card->name, "bourtzi", strlen(rtd->card->name))) {
			lpass_cdc_set_port_map(lpass_cdc_component,
					ARRAY_SIZE(sm_rx_port_map_legacy),
					sm_rx_port_map_legacy);
		} else {
			lpass_cdc_set_port_map(lpass_cdc_component,
					ARRAY_SIZE(sm_rx_port_map), sm_rx_port_map);
		}
	}

	card = rtd->card->snd_card;
	if (!pdata->codec_root) {
		entry = msm_snd_info_create_subdir(card->module, "codecs",
						 card->proc_root);
		if (!entry) {
			pr_debug("%s: Cannot create codecs module entry\n",
				 __func__);
			return ret;
		}
		pdata->codec_root = entry;
	}
	lpass_cdc_info_create_codec_entry(pdata->codec_root, lpass_cdc_component);
	lpass_cdc_register_wake_irq(lpass_cdc_component, false);

	if (pdata->wcd_disabled)
		goto done;

	component = snd_soc_rtdcom_lookup(rtd, WCD939X_DRV_NAME);
	if (!component) {
		pr_err("%s could not find component for %s\n",
			__func__, WCD939X_DRV_NAME);
		component = snd_soc_rtdcom_lookup(rtd, WCD9378_DRV_NAME);
		if (!component) {
			pr_err("%s could not find component for %s\n",
			__func__, WCD9378_DRV_NAME);
			component = snd_soc_rtdcom_lookup(rtd, WCD937X_DRV_NAME);
			if (!component) {
				pr_err("%s component is NULL\n", __func__);
				return -EINVAL;
			}
			pdata->wcd_used = WCD937X_DEV_INDEX;
		} else {
			pdata->wcd_used = WCD9378_DEV_INDEX;
		}
	} else {
		pdata->wcd_used = WCD939X_DEV_INDEX;
	}
	dapm = snd_soc_component_get_dapm(component);
	card = component->card->snd_card;

	snd_soc_dapm_ignore_suspend(dapm, "EAR");
	if (pdata->wcd_used != WCD939X_DEV_INDEX)
		snd_soc_dapm_ignore_suspend(dapm, "AUX");
	snd_soc_dapm_ignore_suspend(dapm, "HPHL");
	snd_soc_dapm_ignore_suspend(dapm, "HPHR");
	snd_soc_dapm_ignore_suspend(dapm, "AMIC1");
	snd_soc_dapm_ignore_suspend(dapm, "AMIC2");
	snd_soc_dapm_ignore_suspend(dapm, "AMIC3");
	snd_soc_dapm_ignore_suspend(dapm, "AMIC4");
	snd_soc_dapm_sync(dapm);

	pdata = snd_soc_card_get_drvdata(component->card);
	if (!pdata->codec_root) {
		entry = msm_snd_info_create_subdir(card->module, "codecs",
						 card->proc_root);
		if (!entry) {
			dev_dbg(component->dev, "%s: Cannot create codecs module entry\n",
				 __func__);
			 return 0;
		}
		pdata->codec_root = entry;
	}
	if (pdata->wcd_used == WCD9378_DEV_INDEX) {
		wcd9378_info_create_codec_entry(pdata->codec_root, component);
	}  else if (pdata->wcd_used == WCD937X_DEV_INDEX) {
		wcd937x_info_create_codec_entry(pdata->codec_root, component);
		codec_variant = wcd937x_get_codec_variant(component);
		dev_dbg(component->dev, "%s: variant %d\n",__func__, codec_variant);
	} else {
		wcd939x_info_create_codec_entry(pdata->codec_root, component);
		codec_variant = wcd939x_get_codec_variant(component);
		dev_dbg(component->dev, "%s: variant %d\n", __func__, codec_variant);
	}
#ifndef CONFIG_BOLERO_VER_2P2
	if (codec_variant == WCD9395)
		ret = lpass_cdc_rx_set_fir_capability(lpass_cdc_component, true);
	else
		ret = lpass_cdc_rx_set_fir_capability(lpass_cdc_component, false);
#endif
	if (ret < 0) {
		dev_err_ratelimited(component->dev, "%s: set fir capability failed: %d\n",
			__func__, ret);
		return ret;
	}
done:
	msm_common_dai_link_init(rtd);

	return ret;
}

static int canoe_ssr_enable(struct device *dev, void *data)
{
	struct platform_device *pdev = to_platform_device(dev);
	struct snd_soc_card *card = platform_get_drvdata(pdev);
	struct snd_soc_pcm_runtime *rtd = NULL, *rtd_wcd = NULL, *rtd_wsa = NULL;
	struct msm_asoc_mach_data *pdata = NULL;
	int ret = 0;

	if (!card) {
		dev_err_ratelimited(dev, "%s: card is NULL\n", __func__);
		ret = -EINVAL;
		goto err;
	}

	if (!strcmp(card->name, "canoe-stub-snd-card")) {
		/* TODO */
		dev_dbg(dev, "%s: TODO \n", __func__);
	}

	snd_card_notify_user(SND_CARD_STATUS_ONLINE);
	dev_dbg(dev, "%s: setting snd_card to ONLINE\n", __func__);

	pdata = snd_soc_card_get_drvdata(card);
	if (!pdata) {
		dev_dbg(dev, "%s: pdata is NULL \n", __func__);
		goto err;
	}
	rtd_wcd = snd_soc_get_pcm_runtime(card, &card->dai_link[0]);
	if (!rtd_wcd) {
		dev_dbg(dev,
			"%s: snd_soc_get_pcm_runtime for %s failed!\n",
			__func__, card->dai_link[0].name);
	}

	if (pdata->wsa_max_devs > 0) {
		rtd_wsa = snd_soc_get_pcm_runtime(card,
			&card->dai_link[ARRAY_SIZE(msm_rx_cdc_dma_be_dai_links) - 1]);
		if (!rtd_wsa) {
			dev_dbg(dev,
			"%s: snd_soc_get_pcm_runtime for %s failed!\n",
			__func__, card->dai_link[ARRAY_SIZE(msm_rx_cdc_dma_be_dai_links) - 1].name);
		}
	}
	/* set UPD configuration */
	if(!pdata->upd_config.backend_used) {
		dev_dbg(dev,
		"%s: upd- backend_used is NULL\n", __func__);
		goto err;
	}
	if (!strcmp(pdata->upd_config.backend_used, "wsa")) {
		if (!rtd_wsa)
			goto err;
		else
			rtd = rtd_wsa;
	} else if(!strcmp(pdata->upd_config.backend_used, "wcd")) {
		if (!rtd_wcd &&!pdata->wcd_disabled)
			goto err;
		else
			rtd = rtd_wcd;
	} else {
		dev_err_ratelimited(card->dev, "%s: Invalid backend to set UPD config\n",
			__func__);
		goto err;
	}

	msm_set_upd_config(rtd);

err:
	return ret;
}

static void canoe_ssr_disable(struct device *dev, void *data)
{
	struct platform_device *pdev = to_platform_device(dev);
	struct snd_soc_card *card = platform_get_drvdata(pdev);

	if (!card) {
		dev_err_ratelimited(dev, "%s: card is NULL\n", __func__);
		return;
	}

	dev_dbg(dev, "%s: setting snd_card to OFFLINE\n", __func__);
	snd_card_notify_user(SND_CARD_STATUS_OFFLINE);

	if (!strcmp(card->name, "canoe-stub-snd-card")) {
		/* TODO */
		dev_dbg(dev, "%s: TODO \n", __func__);
	}
}

static const struct snd_event_ops canoe_ssr_ops = {
	.enable = canoe_ssr_enable,
	.disable = canoe_ssr_disable,
};

static int msm_audio_ssr_compare(struct device *dev, void *data)
{
	struct device_node *node = data;

	dev_dbg(dev, "%s: dev->of_node = 0x%p, node = 0x%p\n",
		__func__, dev->of_node, node);
	return (dev->of_node && dev->of_node == node);
}

static int msm_audio_ssr_register(struct device *dev)
{
	struct snd_event_clients *ssr_clients = NULL;
	struct device_node **nodes;
	int ret, i, count;

	count = of_count_phandle_with_args(dev->of_node,
					  "qcom,msm_audio_ssr_devs", NULL);
	if (count <= 0)
		return count < 0 ? count : -EINVAL;
	nodes = devm_kcalloc(dev, count, sizeof(*nodes), GFP_KERNEL);
	if (!nodes)
		return -ENOMEM;
	for (i = 0; i < count; i++) {
		nodes[i] = msm_audio_parse_phandle(dev, "qcom,msm_audio_ssr_devs", i);
		if (IS_ERR(nodes[i]))
			return PTR_ERR(nodes[i]);
		if (!nodes[i])
			return -EINVAL;
	}

	for (i = 0; i < count; i++)
		snd_event_mstr_add_client(&ssr_clients,
					msm_audio_ssr_compare, nodes[i]);

	ret = snd_event_master_register(dev, &canoe_ssr_ops,
					ssr_clients, NULL);
	if (ret)
		return ret;
	ret = snd_event_notify(dev, SND_EVENT_UP);
	if (ret)
		snd_event_master_deregister(dev);

	return ret;
}

struct msm_common_pdata *msm_common_get_pdata(struct snd_soc_card *card)
{
	struct msm_asoc_mach_data *pdata = snd_soc_card_get_drvdata(card);

	if (!pdata)
		return NULL;

	return pdata->common_pdata;
}

void msm_common_set_pdata(struct snd_soc_card *card,
			  struct msm_common_pdata *common_pdata)
{
	struct msm_asoc_mach_data *pdata = snd_soc_card_get_drvdata(card);

	if (!pdata)
		return;

	pdata->common_pdata = common_pdata;
}

static int msm_asoc_parse_soundcard_name(struct platform_device *pdev,
				struct snd_soc_card *card)
{
	int ret = 0;
	u32 part_info = 0;

	card->name = NULL;
	ret = qcom_socinfo_part_word(PART_SLC, true, &part_info);
	if (ret < 0)
		dev_dbg(&pdev->dev, "%s: socinfo_get_subpart_info failed, err:%d\n",
			__func__, ret);

	if (part_info) {
		ret = snd_soc_of_parse_card_name(card, "qcom,slc-model");
		if (ret || !card->name) {
			dev_dbg(&pdev->dev,
				"%s: parse slc card name failed, err:%d, falling back to qcom,model\n",
				__func__, ret);
			ret = snd_soc_of_parse_card_name(card, "qcom,model");
		}
	} else {
		ret = snd_soc_of_parse_card_name(card, "qcom,model");
	}

	if (ret)
		dev_err(&pdev->dev, "%s: parse card name failed, err:%d\n",
			__func__, ret);

	return ret;
}

static int msm_audio_prepare_dmic(struct device *dev, const char *prop,
				   struct device_node **node)
{
	*node = msm_audio_parse_phandle(dev, prop, 0);
	if (IS_ERR(*node))
		return PTR_ERR(*node);
	if (!*node)
		return of_find_property(dev->of_node, prop, NULL) ? -EINVAL : 0;
	return msm_cdc_pinctrl_set_wakeup_capable(*node, false);
}

static int msm_asoc_machine_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = NULL;
	struct msm_asoc_mach_data *pdata = NULL;
	int ret = 0;
	struct clk *lpass_audio_hw_vote = NULL;
	const struct of_device_id *match;

	if (!pdev->dev.of_node) {
		dev_err(&pdev->dev, "%s: No platform supplied from device tree\n", __func__);
		return -EINVAL;
	}
	pdata = devm_kzalloc(&pdev->dev,
			sizeof(struct msm_asoc_mach_data), GFP_KERNEL);
	if (!pdata)
		return -ENOMEM;

	of_property_read_u32(pdev->dev.of_node,
						"qcom,wcd-disabled",
						&pdata->wcd_disabled);

	/* Get maximum WSA device count for this platform */
	ret = of_property_read_u32(pdev->dev.of_node,
		"qcom,wsa-max-devs", &pdata->wsa_max_devs);
	if (ret) {
		dev_info(&pdev->dev,
		"%s: wsa-max-devs property missing in DT %s, ret = %d\n",
		__func__, pdev->dev.of_node->full_name, ret);
		pdata->wsa_max_devs = 0;
	}

	/* Check if WSA2 Backends were used for dedicated usecase */
	pdata->dedicated_wsa2 = of_find_property(pdev->dev.of_node,
				"qcom,dedicated-wsa2", NULL);

	card = populate_snd_card_dailinks(&pdev->dev, pdata->wsa_max_devs);
	if (IS_ERR(card)) {
		ret = PTR_ERR(card);
		dev_err_probe(&pdev->dev, ret, "allocate sound-card links\n");
		goto err;
	}

	match = of_match_node(canoe_asoc_machine_of_match, pdev->dev.of_node);
	if (!match) {
		dev_err(&pdev->dev, "%s: No DT match found for sound card\n",
			__func__);
		ret = -EINVAL;
		goto err;
	}

	card->dev = &pdev->dev;
	platform_set_drvdata(pdev, card);
	snd_soc_card_set_drvdata(card, pdata);

	ret = msm_asoc_parse_soundcard_name(pdev, card);
	if (ret) {
		dev_err(&pdev->dev, "%s: parse soundcard name failed, err:%d\n",
				__func__, ret);
		goto err;
	}

	if(!strcmp(match->data, "codec")) {
		ret = snd_soc_of_parse_audio_routing(card, "qcom,audio-routing");
		if (ret) {
			dev_err(&pdev->dev, "%s: parse audio routing failed, err:%d\n",
				__func__, ret);
			goto err;
		}
	}

	ret = myron_tfa_configure_links(card);
	if (ret) {
		dev_err_probe(&pdev->dev, ret, "configure primary TDM amplifier links\n");
		goto err;
	}

	ret = msm_populate_dai_link_component_of_node(card);
	if (ret)
		goto err;

	/* parse upd configuration */
	msm_parse_upd_configuration(pdev, pdata);



	pdata->fsa_handle = msm_audio_parse_phandle(&pdev->dev,
						"fsa4480-i2c-handle", 0);
	if (IS_ERR(pdata->fsa_handle)) {
		ret = PTR_ERR(pdata->fsa_handle);
		goto err;
	}
	pdata->wcd_usbss_handle = msm_audio_parse_phandle(&pdev->dev,
					"wcd939x-i2c-handle", 0);
	if (IS_ERR(pdata->wcd_usbss_handle)) {
		ret = PTR_ERR(pdata->wcd_usbss_handle);
		goto err;
	}
	if (pdata->wcd_usbss_handle &&
	    !of_device_is_available(pdata->wcd_usbss_handle))
		pdata->wcd_usbss_handle = NULL;

	wcd_mbhc_cfg.swap_gnd_mic = (pdata->wcd_usbss_handle || pdata->fsa_handle) ?
				 msm_usbc_swap_gnd_mic : NULL;

	/* Resolve and initialize the real pins/clock/common state before ALSA
	 * publishes a card. ASoC can defer; no live controls may outlast it. */
	ret = msm_audio_prepare_dmic(&pdev->dev, "qcom,cdc-dmic01-gpios",
				     &pdata->dmic01_gpio_p);
	if (!ret)
		ret = msm_audio_prepare_dmic(&pdev->dev, "qcom,cdc-dmic23-gpios",
					     &pdata->dmic23_gpio_p);
	if (!ret)
		ret = msm_audio_prepare_dmic(&pdev->dev, "qcom,cdc-dmic45-gpios",
					     &pdata->dmic45_gpio_p);
	if (!ret)
		ret = msm_audio_prepare_dmic(&pdev->dev, "qcom,cdc-dmic67-gpios",
					     &pdata->dmic67_gpio_p);
	if (ret) {
		dev_err_probe(&pdev->dev, ret, "prepare DMIC pinctrl suppliers\n");
		goto err;
	}

	/* Register LPASS audio hw vote */
	lpass_audio_hw_vote = !strcmp(match->data, "codec") ?
		devm_clk_get(&pdev->dev, "lpass_audio_hw_vote") :
		devm_clk_get_optional(&pdev->dev, "lpass_audio_hw_vote");
	if (IS_ERR(lpass_audio_hw_vote)) {
		ret = PTR_ERR(lpass_audio_hw_vote);
		dev_err_probe(&pdev->dev, ret, "LPASS audio vote clock\n");
		goto err;
	}
	pdata->lpass_audio_hw_vote = lpass_audio_hw_vote;
	pdata->core_audio_vote_count = 0;

	ret = msm_common_snd_init(pdev, card);
	if (ret) {
		dev_err_probe(&pdev->dev, ret, "initialize audio backends\n");
		goto err;
	}
	/* Use one explicit registration/cleanup pair, not devm plus a second
	 * unregister in remove. Common state must survive the final unbind. */
	ret = snd_soc_register_card(card);
	if (ret) {
		dev_err_probe(&pdev->dev, ret, "register ASoC card %s\n", card->name);
		goto err_common;
	}
	if (is_snd_event_fwk_enabled() && !strcmp(match->data, "codec")) {
		ret = msm_audio_ssr_register(&pdev->dev);
		if (ret) {
			dev_err_probe(&pdev->dev, ret, "register audio SSR master\n");
			goto err_card;
		}
	} else {
		snd_card_set_card_status(SND_CARD_STATUS_ONLINE);
	}

	is_initial_boot = true;
	dev_info(&pdev->dev, "%s: Sound card %s registered\n",
		 __func__, card->name);
	return 0;
err_card:
	snd_soc_unregister_card(card);
err_common:
	msm_common_snd_deinit(pdata->common_pdata);
	pdata->common_pdata = NULL;
err:
	platform_set_drvdata(pdev, NULL);
	return ret;
}
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 10, 0)
static void msm_asoc_machine_remove(struct platform_device *pdev)
#else
static int msm_asoc_machine_remove(struct platform_device *pdev)
#endif
{
	struct snd_soc_card *card = platform_get_drvdata(pdev);
	struct msm_asoc_mach_data *pdata = NULL;
	struct msm_common_pdata *common_pdata = NULL;

	if (card)
		pdata = snd_soc_card_get_drvdata(card);

	if (pdata)
		common_pdata = pdata->common_pdata;

	if (card) {
		snd_event_master_deregister(&pdev->dev);
		snd_card_set_card_status(SND_CARD_STATUS_OFFLINE);
		snd_soc_unregister_card(card);
	}
	msm_common_snd_deinit(common_pdata);
	if (pdata)
		pdata->common_pdata = NULL;
	platform_set_drvdata(pdev, NULL);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 10, 0)
	return 0;
#endif
}

static struct platform_driver canoe_asoc_machine_driver = {
	.driver = {
		.name = DRV_NAME,
		.owner = THIS_MODULE,
		.pm = &snd_soc_pm_ops,
		.of_match_table = canoe_asoc_machine_of_match,
		.suppress_bind_attrs = true,
	},
	.probe = msm_asoc_machine_probe,
	.remove = msm_asoc_machine_remove,
};

static int __init msm_asoc_machine_init(void)
{
	int ret = snd_card_sysfs_init();

	if (ret)
		return ret;
	ret = platform_driver_register(&canoe_asoc_machine_driver);
	if (ret)
		snd_card_sysfs_deinit();
	return ret;
}
module_init(msm_asoc_machine_init);

static void __exit msm_asoc_machine_exit(void)
{
	platform_driver_unregister(&canoe_asoc_machine_driver);
	snd_card_sysfs_deinit();
}
module_exit(msm_asoc_machine_exit);

#ifndef CONFIG_AUDIO_BTFM_PROXY
MODULE_SOFTDEP("pre: bt_fm_slim");
#else
MODULE_SOFTDEP("pre: btfmcodec bt_fm_swr");
#endif
MODULE_DESCRIPTION("ALSA SoC msm");
MODULE_LICENSE("GPL v2");
MODULE_ALIAS("platform:" DRV_NAME);
MODULE_VERSION("myron-v45-asoc");
MODULE_DEVICE_TABLE(of, canoe_asoc_machine_of_match);
