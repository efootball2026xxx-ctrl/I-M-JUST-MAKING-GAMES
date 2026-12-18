TARGET      := ps3devil
BUILD       := build
SOURCES     := source
INCLUDES    := include

TITLE       := LEVEL DEVIL PS3
APPID       := DEVIL0001
CONTENTID   := UP0001-DEVIL0001_00-0000000000000000

CFLAGS      := -O2 -Wall
LIBS        := -lrsx -lgcm_sys -lsysutil -lio -lm

include $(PSL1GHT)/ppu_rules
