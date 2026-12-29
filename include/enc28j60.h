// SPDX-License-Identifier: GPL-2.0-only

#ifndef __ENC28J60_H__
#define __ENC28J60_H__

#include <linux/netdevice.h>
#include <linux/workqueue.h>

#define _DEV_NAME "enc28j60"

#define NETIF_MSG_DEFAULT (NETIF_MSG_DRV | NETIF_MSG_PROBE |        \
                            NETIF_MSG_IFDOWN | NETIF_MSG_IFUP |     \
                            NETIF_MSG_RX_ERR | NETIF_MSG_TX_ERR)

struct enc28j60_priv {
	struct work_struct tx_work;
	struct spi_device *spi;
	struct net_device *net;
	struct sk_buff *npkt;
	struct mutex lock;
	bool full_duplex;
	u32 msg_enable;
	int npkt_addr;
	bool hw_up;
	u32 irq;
	u8 bank; /* current selected bank; BSEL */
	u8 cmd;
};

/* The Ethernet buffer contains transmit and receive
 * memory used by the Ethernet controller. The entire
 * buffer is 8 Kbytes, divided into separate receive and
 * transmit buffer space
 */

/* Errata workaround #5
 * All memory between and including the
 * ERXST and ERXND (Receive buffer start/end pointer) addresses
 * will be dedicated to the receive hardware (Same for tx)
 */
#define RX_BUF_START        (0x0000)
#define RX_BUF_END          (0x1FFF - ((ETH_FRAME_LEN) + 16))
#define TX_BUF_START        ((RX_BUF_END) + 1)
#define TX_BUF_END          (0x1FFF)

#define MAX_TRANSFER_BUF    (ETH_FRAME_LEN + 16) /* 1530 */

#define MASK_DUAL_ETHER_BYTE    GENMASK(12, 0)

/* Receive Buffer Start and End location */
#define ERXSTL 0x08
#define ERXSTH 0x09
#define ERXNDL 0x0A
#define ERXNDH 0x0B

/* Transmit Buffer Start and End location */
#define ETXSTL 0x04
#define ETXSTH 0x05
#define ETXNDL 0x06
#define ETXNDH 0x07

#define ERDPTL 0x00
#define ERDPTH 0x01
#define EWRPTL 0x02
#define EWRPTH 0x03

#define ERXRDPTL 0x0C
#define ERXRDPTH 0x0D
#define ERXWRPTL 0x0E
#define ERXWRPTH 0x0F

/* SPI instruction set commands */
#define READ_CTL_REG    0x0 /* 000 */
#define WRITE_CTL_REG   0x2 /* 010 */
#define READ_BUF_MEM    0x1 /* 001 */
#define WRITE_BUF_MEM   0x3 /* 011 */
#define WRBM_CONST      0x1A
#define BIT_FIELD_SET   0x4 /* 100 */
#define BIT_FIELD_CLEAR 0x5 /* 101 */
#define SYS_RESET_CMD   0x7 /* 111 */

/* Control registers */

/* 11 = SPI accesses registers in Bank 3
 * 10 = SPI accesses registers in Bank 2
 * 01 = SPI accesses registers in Bank 1
 * 00 = SPI accesses registers in Bank 0
 */
enum enc28j60_banks {
        BANK0,
        BANK1,
        BANK2,
        BANK3,
};

/* bank-indepedent registers */
#define ECON1           0x1F
#define ECON1_RXEN      BIT(2)
#define ECON1_TXRTS     BIT(3)
#define ECON1_TXRST     BIT(7)
#define ECON1_BSEL_MASK GENMASK(1, 0)
#define BIT_BSEL0       BIT(0)
#define BIT_BSEL1       BIT(1)

#define ECON2           0x1E
#define ECON2_PWRSV     BIT(5)
#define ECON2_PKTDEC    BIT(6)
#define ECON2_AUTOINC   BIT(7)

/* ESTAT: ETHERNET STATUS REGISTER */
#define ESTAT           0x1D
#define ESTAT_TXABRT    BIT(1) /* Transmit Abort Error bit */
#define ESTAT_LATECOL   BIT(4) /* Late Collision Error bit */

/* EIE: ETHERNET INTERRUPT ENABLE REGISTER
 * EIE.RXERIE interrupt is typically issued whenever a packet is
 * dropped due to insufficient buffer space
 */
#define EIE             0x1B
#define EIE_RXERIE      BIT(0) /* Receive Error Interrupt Enable bit */
#define EIE_TXERIE      BIT(1) /* Transmit Error Interrupt Enable bit */
#define EIE_TXIE        BIT(3) /* Transmit Enable bit */
#define EIE_PKTIE       BIT(6) /* Receive Packet Pending Interrupt Enable bit */
#define EIE_INTIE       BIT(7) /* Global INT Interrupt Enable bit */

/* EIR: ETHERNET INTERRUPT REQUEST (FLAG) REGISTER */
#define EIR         0x1C
#define EIR_RXERIF  BIT(0)
#define EIR_TXERIF  BIT(1)
#define EIR_TXIF    BIT(3) /* Transmit Interrupt Flag bit */
#define EIR_PKTIF   BIT(6) /* Receive Packet Pending Interrupt Flag bit */

/* Bank 1 */
#define EPKTCNT 0x19

/* Bank 2 */
#define MACON1          0x00
#define MACON1_MARXEN   BIT(0)
#define MACON1_RXPAUS   BIT(2)
#define MACON1_TXPAUS   BIT(3)
#define MACON3          0x02
#define MACON3_FULDPX   BIT(0)
#define MACON3_FRMLNEN  BIT(1)
#define MACON3_TXCRCEN  BIT(4)
#define MACON3_PADCFG   GENMASK(7, 5)
#define MABBIPG         0x04
#define BBIPG_FULDPX    0x15
#define MAIPGL          0x06
#define MAIPGH          0x07

#define MIREGADR        0x14
#define MICMD           0x12

#define MIWRL 0x16
#define MIWRH 0x17
#define MIRDL 0x18
#define MIRDH 0x19

/* MAMXFL registers represent the maximum frame length
 * to be permitted to be received or transmitted.
 */
#define MAX_FRAME_LEN   1518U
#define MAMXFLL         0x0A
#define MAMXFLH         0x0B

/* Bank 3 */

/* The enc28j60's register map layouts
 * the mac address registers as MAADR5 at
 * address 00h, and so on
 */
enum enc28j60_mac_addr_layout {
	MAADR5, /* 00h */
	MAADR6,
	MAADR3,
	MAADR4,
	MAADR1,
	MAADR2, /* 05h */
};

#define MISTAT 0x0A

/* PHY registers provide configuration and control of the PHY,
 * as well as status info about its operation. PHY registers are
 * 16 bits in width. Only 9 PHY addresses are implemented
 * access is through a special set of MAC control registers
 * that implement MIIM
 */

#define PHCON1 		0x00
#define PHCON1_PDPXMD	BIT(8)

#define PHSTAT1 	0x01

#endif /* __ENC28J60_H__ */