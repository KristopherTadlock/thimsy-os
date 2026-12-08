# deps.d/sys.mk (SEAM-SYS, CU-SEAM-SYS): Nano's airplane mode and Reset Wi-Fi &
# Bluetooth. Both are Nano's own code over the session and the system actions
# (nano/platform/seams/Radios.h), with no library; the switches define the
# NANO_FEATURE_* their capabilities' Linux rules read.
THIMSY_NANO_CONF_OPTS += -DNANO_WITH_AIRPLANE=ON -DNANO_WITH_RESET_RADIOS=ON
