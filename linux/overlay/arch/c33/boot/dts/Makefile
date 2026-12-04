# SPDX-License-Identifier: GPL-2.0
dtb-y += $(addsuffix .dtb, $(CONFIG_BUILTIN_DTB_NAME))
# The KV260's, passed by the ARM side rather than built in.
dtb-y += kv260.dtb
# The card on mmc_spi, for comparison with s1c33-sd.
dtb-$(CONFIG_SPI_S1C33) += wikireader-mmc-spi.dtb
