# SPDX-License-Identifier: GPL-2.0
dtb-y += $(addsuffix .dtb, $(CONFIG_BUILTIN_DTB_NAME))
# The FPGA builds of the WikiReader. setup_arch() selects one of the trees.
dtb-$(CONFIG_BUILTIN_DTB_ALL) += onechipbook12.dtb tang-primer-20k.dtb
# The KV260's, passed by the ARM side.
dtb-$(CONFIG_MMU) += kv260.dtb
# The card on mmc_spi, for comparison with s1c33-sd.
dtb-$(CONFIG_SPI_S1C33) += wikireader-mmc-spi.dtb
