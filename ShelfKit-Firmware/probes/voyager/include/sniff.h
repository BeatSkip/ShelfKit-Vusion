/**
 * @file sniff.h
 * @brief CC1101 receive-only sniffer for the Axsem fleet (USB port 1), see sniff.c
 */

#ifndef SNIFF_H
#define SNIFF_H

#include <stdbool.h>

#define RADIO_ADDR_LEN_SNIFF    3   /* AX5043 MAC address: dst lo, dst hi, network id */

bool sniff_init(void);
void sniff_task(void);
void sniff_banner(void);

#endif /* SNIFF_H */
