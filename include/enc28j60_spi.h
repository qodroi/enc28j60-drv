// SPDX-License-Identifier: GPL-2.0-only

#ifndef __ENC28J60_SPI_H__
#define __ENC28J60_SPI_H__

/* SPI instruction set defines 7 instructions for use by the SPI
 * interface, opcode is 3-bit followed by a 5-bit argument
 */
#define SPI_INSR(opcode, arg) ((u8)((opcode << 5) | (arg & 0x1F)))

/* Soft Reset command, refer to data sheet for more information */
void enc28j60_soft_reset(struct spi_device *);

/* SPI control register instructions */

/* Write to register */
int spi_reg_write(struct spi_device *, u8, u8);

/* Read register content */
int spi_reg_read(struct spi_device *, u8);

/* The Bit Field Set (BFS) command is used to set up to
 * 8 bits in any of the ETH Control registers.
 * The BFS command performs a bit-wise OR operation
 */
int spi_bitfs(struct spi_device *, u8, u8);

/* The Bit Field Clear (BFC) command is used to clear up
 * to 8 bits in any of the ETH Control registers. The BFC
 * performs a bit-wise NOTAND operation.
 */
int spi_bitfc(struct spi_device *, u8, u8);

/* Select a bank to address a certain register
 * FIXME: This should be embedded and done automatically
 * inside the register read/write functions
 */
int spi_sel_bank(struct spi_device *, u8);

/* No lock held r/w variants */
int __spi_reg_write(struct spi_device *, u8, u8);
int __spi_reg_read(struct spi_device *, u8);
int __spi_sel_bank(struct spi_device *, u8);
int __spi_bitfs(struct spi_device *, u8, u8);
int __spi_bitfc(struct spi_device *, u8, u8);

/* Read a MAC register. This operations requires
 * a seperate function because MAC registers first
 * return a dummy byte and then the actual content
 */
int __spi_mac_read(struct spi_device *, u8);

/* Read/Write word size. Some registers need 2 bytes
 * so one read is for the low part and the other is
 * for the high part of the register
 */
int __spi_r16(struct spi_device *, u8);
void __spi_w16(struct spi_device *, u8, u16);

/* Ethernet Buffer operations */
int spi_fifo_write(struct spi_device *, u8 *, size_t);
int spi_fifo_read(struct spi_device *, u8 *, size_t);

/* Read/Write a PHY register */
int __spi_phy_read(struct net_device *, u8);
void __spi_phy_write(struct net_device *, u8, u16);

int spi_phy_read(struct net_device *, u8);
void spi_phy_write(struct net_device *, u8, u16);

#endif /* __ENC28J60_SPI_H__ */
