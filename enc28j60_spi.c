// SPDX-License-Identifier: GPL-2.0-only

/* Access, read and write on the
 * ENC28J60 board. */

#define pr_fmt(fmt) "%s: " fmt, __func__

#include <linux/iopoll.h>
#include <linux/spi/spi.h>
#include <linux/bitfield.h>

#include "enc28j60.h"
#include "enc28j60_spi.h"

int __spi_r16(struct spi_device *spi, u8 reglow)
{
	int low, high;

	low = __spi_reg_read(spi, reglow);
	high = __spi_reg_read(spi, reglow + 1);

	return (low < 0 || high < 0) ? 0 : ((high << 8) | low);
}

void __spi_w16(struct spi_device *spi, u8 reglow, u16 val)
{
	__spi_reg_write(spi, reglow, (val & 0xFF));
	__spi_reg_write(spi, reglow + 1, (val >> 8));
}

void enc28j60_soft_reset(struct spi_device *spi)
{
	u8 cmd;

	cmd = SPI_INSR(SYS_RESET_CMD, 0x1F);
	spi_write(spi, &cmd, sizeof(cmd));

	/* Errata (2), sleep at least 1 ms for
	 * the device to be ready
	 */
	udelay(1000);
}

int __spi_mac_read(struct spi_device *spi, u8 reg)
{
	u8 cmd = SPI_INSR(READ_CTL_REG, reg);
	u8 rx[2] = { 0 };

	if (spi_write_then_read(spi, &cmd, 1, rx, 2))
		return 0;

	return rx[1];
}

int spi_phy_read(struct net_device *net, u8 reg)
{
	struct enc28j60_priv *priv = netdev_priv(net);
	int val;

	mutex_lock(&priv->lock);
	val = __spi_phy_read(net, reg);
	mutex_unlock(&priv->lock);

	return val;
}

int __spi_phy_read(struct net_device *net, u8 reg)
{
	struct enc28j60_priv *priv = netdev_priv(net);
	u8 micmd = 0;
	u8 mistat;
	int ret;

	__spi_sel_bank(priv->spi, BANK2);

	/* Write the MII register addr (<4:0>) first to MIREGADR */
	__spi_reg_write(priv->spi, MIREGADR, reg);

	/* Set the MICMD.MIIRD bit, MISTAT.BUSY is now set */
	micmd |= BIT(0); /* MII Read Enable bit (MIIRD) bit */
	__spi_reg_write(priv->spi, MICMD, micmd);

	__spi_sel_bank(priv->spi, BANK3); /* For MISTAT */
	ret = read_poll_timeout(__spi_mac_read, mistat, !(mistat & BIT(0)), 10,
				1000, false, priv->spi, MISTAT);
	if (ret)
		return 0;

	/* Clear the MIIRD bit */
	micmd &= ~BIT(0);
	__spi_sel_bank(priv->spi, BANK2);
	__spi_reg_write(priv->spi, MICMD, micmd);

	/* Finally read the data from MIRDH */
	ret = __spi_r16(priv->spi, MIRDL);

	return ret;
}

void __spi_phy_write(struct net_device *net, u8 reg, u16 val)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	__spi_sel_bank(priv->spi, BANK2);

	/* First write address of the PHY reg to MIREGADR */
	__spi_reg_write(priv->spi, MIREGADR, reg);

	/* Write the lower and upper 8 bits of data into MIWRL/MIWRH.
	 * Writing to this register automatically begins the
	 * MIIM transaction. The MISTAT.BUSY bit becomes set
	 */
	__spi_reg_write(priv->spi, MIWRL, (u8)(val & 0xFF));
	__spi_reg_write(priv->spi, MIWRH, (u8)(val >> 8));
}

void spi_phy_write(struct net_device *net, u8 reg, u16 val)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	mutex_lock(&priv->lock);
	__spi_phy_write(net, reg, val);
	mutex_unlock(&priv->lock);
}

int spi_reg_read(struct spi_device *spi, u8 reg)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	int ret;

	mutex_lock(&priv->lock);
	ret = __spi_reg_read(spi, reg);
	mutex_unlock(&priv->lock);

	return ret;
}

int __spi_reg_read(struct spi_device *spi, u8 reg)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	int ret;
	u8 cmd;

	lockdep_assert_held(&priv->lock);

	cmd = SPI_INSR(READ_CTL_REG, reg);

	ret = spi_w8r8(spi, cmd);

	if (ret < 0 && netif_msg_drv(priv)) {
		dev_err(&spi->dev, "failed read on reg:%x, err: %d\n", reg,
			ret);
		return ret;
	}

	return ret;
}

int spi_reg_write(struct spi_device *spi, u8 reg, u8 val)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	int ret;

	mutex_lock(&priv->lock);
	ret = __spi_reg_write(spi, reg, val);
	mutex_unlock(&priv->lock);

	return ret;
}

int __spi_reg_write(struct spi_device *spi, u8 reg, u8 val)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	char buf[2] = { 0 };
	int ret;
	u8 cmd;

	lockdep_assert_held(&priv->lock);

	cmd = SPI_INSR(WRITE_CTL_REG, reg);

	buf[0] = cmd;
	buf[1] = val;

	ret = spi_write(spi, &buf, sizeof(buf));

	if (ret && netif_msg_drv(priv)) {
		dev_err(&spi->dev, "failed write on reg:%x, err: %d\n", reg,
			ret);
		return ret;
	}

	return ret;
}

int __spi_bitfs(struct spi_device *spi, u8 reg, u8 mask)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	char buf[2] = { 0 };
	int ret;
	u8 cmd;

	lockdep_assert_held(&priv->lock);

	cmd = SPI_INSR(BIT_FIELD_SET, reg);

	buf[0] = cmd;
	buf[1] = mask;

	ret = spi_write(spi, &buf, sizeof(buf));

	if (ret && netif_msg_drv(priv)) {
		dev_err(&spi->dev, "failed bfs %x on reg:%x with err: %d\n",
			mask, reg, ret);
	}

	return ret;
}

int spi_bitfs(struct spi_device *spi, u8 reg, u8 mask)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	int ret;

	mutex_lock(&priv->lock);
	ret = __spi_bitfs(spi, reg, mask);
	mutex_unlock(&priv->lock);

	return ret;
}

int __spi_bitfc(struct spi_device *spi, u8 reg, u8 mask)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	char buf[2] = { 0 };
	int ret;
	u8 cmd;

	lockdep_assert_held(&priv->lock);

	cmd = SPI_INSR(BIT_FIELD_CLEAR, reg);

	buf[0] = cmd;
	buf[1] = mask;

	ret = spi_write(spi, &buf, sizeof(buf));

	if (ret && netif_msg_drv(priv)) {
		dev_err(&spi->dev, "failed bfc %x on reg:%x with err: %d\n",
			mask, reg, ret);
	}

	return ret;
}

/* Bit-Field-Clear performs a bitwise AND-NOT operation on the register.
 * BFC can only be used with ETH registers
 */
int spi_bitfc(struct spi_device *spi, u8 reg, u8 mask)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	int ret;

	mutex_lock(&priv->lock);
	ret = __spi_bitfc(spi, reg, mask);
	mutex_unlock(&priv->lock);

	return ret;
}

int __spi_sel_bank(struct spi_device *spi, u8 bank)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);

	lockdep_assert_held(&priv->lock);

	if (priv->bank == bank)
		return 0;

	__spi_bitfc(spi, ECON1, ECON1_BSEL_MASK);
	__spi_bitfs(spi, ECON1, FIELD_PREP(ECON1_BSEL_MASK, bank));
	priv->bank = bank;

	return 0;
}

int spi_sel_bank(struct spi_device *spi, u8 bank)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	int ret;

	mutex_lock(&priv->lock);
	ret = __spi_sel_bank(spi, bank);
	mutex_unlock(&priv->lock);

	return ret;
}

int spi_fifo_write(struct spi_device *spi, u8 *tx_data, size_t length)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	u8 *buf;
	int ret;

	if (length >= MAX_TRANSFER_BUF || length == 0)
		return -EINVAL;

	buf = kmalloc(length + 1, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	buf[0] = SPI_INSR(WRITE_BUF_MEM, WRBM_CONST);

	if (tx_data)
		memcpy(buf + 1, tx_data, length);
	else
		memset(buf + 1, 0x00, length);

	ret = spi_write(priv->spi, buf, length + 1);

	if (ret && netif_msg_drv(priv))
		dev_err(&spi->dev, "wbm failed, err: %d\n", ret);

	kfree(buf);
	return ret;
}

/* Read starts from ERDPT, every read
 * auto-increments the ERDPT (if AUTOINC bit is set)
 */
int spi_fifo_read(struct spi_device *spi, u8 *rx_data, size_t length)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);
	struct spi_transfer xfer[2] = {
		{ .tx_buf = &priv->cmd, .len = 1 },
		{ .rx_buf = rx_data, .len = length },
	};
	int ret;

	priv->cmd = SPI_INSR(READ_BUF_MEM, WRBM_CONST);
	ret = spi_sync_transfer(spi, xfer, ARRAY_SIZE(xfer));
	if (ret && netif_msg_drv(priv))
		dev_err(&spi->dev, "rbm failed, err: %d\n", ret);

	return ret;
}
