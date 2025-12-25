PROGRAM=myclock

#EXTRA_COMPONENTS = extras/sntp
#EXTRA_COMPONENTS = extras/i2c
#EXTRA_COMPONENTS = extras/ds1307
#EXTRA_COMPONENTS = extras/onewire
#EXTRA_COMPONENTS = extras/ds18b20

PROGRAM_SRC_DIR = . ./libs ./help

EXTRA_COMPONENTS = extras/dhcpserver
EXTRA_COMPONENTS = extras/rboot-ota

include ../../esp/esp-open-rtos/common.mk
