FORGE_CERTS := $(DEVICE_PATH)/dtbo/forge_certs.py
APPEND_CERTS := $(DEVICE_PATH)/dtbo/append_certs.py
BOARD_DTBO_CFG := $(DTBO_OUT)/dtboimg.cfg
MKDTIMG := $(HOST_OUT_EXECUTABLES)/mkdtimg$(HOST_EXECUTABLE_SUFFIX)
MKDTBOIMG := $(HOST_OUT_EXECUTABLES)/mkdtboimg$(HOST_EXECUTABLE_SUFFIX)

$(BOARD_PREBUILT_DTBOIMAGE): $(DTC) $(MKDTIMG) $(MKDTBOIMG) $(TARGET_PREBUILT_INT_KERNEL) $(FORGE_CERTS) $(APPEND_CERTS) $(DEVICE_PATH)/dtbo/security/cert1.der $(DEVICE_PATH)/dtbo/security/cert2.der
$(BOARD_PREBUILT_DTBOIMAGE):
	@echo "Building dtbo.img"
	$(call make-dtbo-target,$(KERNEL_DEFCONFIG))
	$(call make-dtbo-target,dtbs)
	$(MKDTBOIMG) cfg_create $@ $(BOARD_DTBO_CFG) -d $(DTBO_OUT)/arch/$(KERNEL_ARCH)/boot/dts
	$(FORGE_CERTS) --dtbo $@ --cert2 $(DEVICE_PATH)/dtbo/security/cert2.der --output $(DTBO_OUT)/cert2_forged.der
	$(APPEND_CERTS) --alignment 16 --cert1 $(DEVICE_PATH)/dtbo/security/cert1.der --cert2 $(DTBO_OUT)/cert2_forged.der --dtbo $@
