# SPDX-License-Identifier: GPL-2.0

DTC_FLAGS += -@ -Wno-interrupt_provider -Wno-interrupts_property -Wno-gpios_property -Wno-reg_format

dtbo-y += a23xq_eur_open_w00_r00.dtbo
dtbo-y += a23xq_eur_open_w00_r01.dtbo
dtbo-y += a23xq_eur_open_w00_r02.dtbo
dtbo-y += a23xq_eur_open_w00_r03.dtbo
dtbo-y += a23xq_eur_open_w00_r04.dtbo
dtbo-y += a23xq_eur_open_w00_r05.dtbo
dtbo-y += a23xq_eur_open_w00_r06.dtbo
dtbo-y += a23xq_eur_open_w00_r09.dtbo
dtbo-y += a23xq_eur_open_w00_r10.dtbo

always-y += $(dtbo-y)
always-y += dtbo.img

MKDTBOIMG ?= $(srctree)/../../tools/libufdt/utils/src/mkdtboimg.py

quiet_cmd_mkdtboimg = DTBOIMG $@
cmd_mkdtboimg = python3 $(MKDTBOIMG) create $@ --page_size=4096 --version=0 $(filter %.dtbo,$^)

$(obj)/dtbo.img: $(addprefix $(obj)/, $(dtbo-y)) FORCE
	$(call if_changed,mkdtboimg)

clean-files := *.dtb *.reverse.dts *.dtbo *.img
