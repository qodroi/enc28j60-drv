// SPDX-License-Identifier: GPL-2.0-only

#define pr_fmt(fmt) "%s: " fmt, __func__

#include <linux/etherdevice.h>
#include <linux/rtnetlink.h>
#include <linux/spi/spi.h>
#include <linux/ethtool.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/skbuff.h>
#include <linux/mutex.h>
#include <linux/init.h>

#include "enc28j60.h"
#include "enc28j60_spi.h"

static bool debug_printk;

static void enc28j60_hardware_init(struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);
	u8 macon1_bits = 0, macon3_bits = 0;
	u16 phcon_val;

	mutex_lock(&priv->lock);

	/* Clear both ECON1 and EIR bit */
	__spi_reg_write(priv->spi, ECON1, 0x00);
	__spi_reg_write(priv->spi, EIR, 0x00);

	__spi_sel_bank(priv->spi, BANK2);

	/* enable packets to be received by the MAC,
	 * enable pause control frame reception/transmission
	 */
	macon1_bits |= MACON1_MARXEN | MACON1_RXPAUS | MACON1_TXPAUS;
	__spi_reg_write(priv->spi, MACON1, macon1_bits);

	/* enable automatic padding: All short frames will be zero-padded to
	 * 64 bytes and a valid CRC will then be appended.
         * enable full-duplex if set, enable transmit CRC
	 */
        macon3_bits |= MACON3_TXCRCEN | MACON3_PADCFG;
        if (priv->full_duplex) {
                macon3_bits |= MACON3_FULDPX;
                /* Write the PDPXMD bit to confirm full-duplex op */
                phcon_val = __spi_phy_read(net, PHCON1);
                phcon_val |= PHCON1_PDPXMD;
                __spi_phy_write(net, PHCON1, phcon_val);
        }
	__spi_reg_write(priv->spi, MACON3, macon3_bits);
	/* Maximum allowed frame length to be transmitted or received */
	__spi_w16(priv->spi, MAMXFLL, MAX_FRAME_LEN);
	/* set inter-frame gap (back-to-back) to 9.6 */
	__spi_reg_write(priv->spi, MABBIPG, BBIPG_FULDPX);
	/* set Non-Back-to-Back Inter-Packet Gap */
	__spi_reg_write(priv->spi, MAIPGL, 0x12);

	/* Initalize ethernet buffer pointers */
	__spi_sel_bank(priv->spi, BANK0);
	__spi_w16(priv->spi, ERXSTL, RX_BUF_START);
	__spi_w16(priv->spi, ERXNDL, RX_BUF_END);
	__spi_w16(priv->spi, ERXRDPTL, RX_BUF_END);
	__spi_w16(priv->spi, ETXSTL, TX_BUF_START);
	__spi_w16(priv->spi, ETXNDL, TX_BUF_END);

	__spi_bitfs(priv->spi, ECON2, ECON2_AUTOINC);

	mutex_unlock(&priv->lock);
}

static size_t rx_fifo_avail_bytes(struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);
	u16 erxwrpt, erxrdpt;
	u16 erxnd, erxst;

	erxwrpt = __spi_r16(priv->spi, ERXWRPTL);
	erxrdpt = __spi_r16(priv->spi, ERXRDPTL);
	erxnd = __spi_r16(priv->spi, ERXNDL);
	erxst = __spi_r16(priv->spi, ERXSTL);

	if (erxwrpt > erxrdpt)
		return (erxnd - erxst) - (erxwrpt - erxrdpt);
	else if (erxwrpt == erxrdpt)
		return (erxnd - erxst);
	return erxrdpt - erxwrpt - 1;
}

/* Errata (14) memory corruption if ERXRDPT is set to an even value */
static inline void rx_fifo_free_bytes(struct enc28j60_priv *priv)
{
	if (priv->npkt_addr - 1 < RX_BUF_START ||
	    priv->npkt_addr - 1 > RX_BUF_END)
		__spi_w16(priv->spi, ERXRDPTL, RX_BUF_END);
	else
		__spi_w16(priv->spi, ERXRDPTL, priv->npkt_addr - 1);
}

static size_t enc28j60_handle_rx_err(struct enc28j60_priv *priv)
{
	return 0;
}

static void enc28j60_rx_path(struct enc28j60_priv *priv)
{
	u8 pkt_metadata[6] = { 0 };
	u16 next_pkt, pkt_size;
	struct sk_buff *skb;
	u16 rsv_flags;

	__spi_sel_bank(priv->spi, BANK0);
	__spi_w16(priv->spi, ERDPTL, priv->npkt_addr);
	spi_fifo_read(priv->spi, pkt_metadata, sizeof(pkt_metadata));

	// recv_space = rx_fifo_avail_bytes(priv->net);

	next_pkt = get_unaligned_le16(&pkt_metadata[0]);
	pkt_size = get_unaligned_le16(&pkt_metadata[2]);
	rsv_flags = get_unaligned_le16(&pkt_metadata[4]);

	/* Maybe loop over rsv_flags with find_next_set_bit */
	if (!(rsv_flags & BIT(7)) || pkt_size < 64 ||
	    pkt_size > MAX_FRAME_LEN) {
		netdev_incr_stat(priv->net, rx_errors);
		goto dec_pkt;
	}

	if (likely(!(priv->net->features & NETIF_F_RXFCS)))
		pkt_size -= ETH_FCS_LEN;

	skb = netdev_alloc_skb_ip_align(priv->net, pkt_size);
	if (unlikely(!skb)) {
		netif_dbg(priv, rx_err, priv->net,
			  "Failed to allocate skb memory\n");
		netdev_incr_stat(priv->net, rx_dropped);
		goto dec_pkt;
	}

	spi_fifo_read(priv->spi, skb_put(skb, pkt_size), pkt_size);
	skb->protocol = eth_type_trans(skb, priv->net);

	netif_rx(skb);
	netdev_incr_stat(priv->net, rx_packets);
	priv->net->stats.rx_bytes += pkt_size;

dec_pkt:
	priv->npkt_addr = next_pkt;
	rx_fifo_free_bytes(priv);

	/* PKTIF automatically be cleared once PKTCNT is 0 */
	__spi_bitfs(priv->spi, ECON2, ECON2_PKTDEC);
}

static size_t enc28j60_rx(struct enc28j60_priv *priv)
{
	u8 eth_pktcnt, i;

	if (!priv->hw_up)
		return 0;

	__spi_sel_bank(priv->spi, BANK1);
	eth_pktcnt = __spi_reg_read(priv->spi, EPKTCNT);

	for (i = 0; i < eth_pktcnt; i++)
		enc28j60_rx_path(priv);

	return eth_pktcnt;
}

static void enc28j60_tx_done(struct enc28j60_priv *priv)
{
	struct net_device *net = priv->net;
	int bytes = 0;
	u8 estat;

	__spi_sel_bank(priv->spi, BANK0);
	__spi_w16(priv->spi, ETXSTL, TX_BUF_START);
	__spi_w16(priv->spi, ETXNDL, TX_BUF_END);

	/* TODO: Check late collision and attempt to retransmit */
	estat = __spi_reg_read(priv->spi, ESTAT);
	if (unlikely(estat & ESTAT_TXABRT)) {
		if (priv->npkt)
			kfree_skb(priv->npkt);
		netif_dbg(priv, tx_err, net,
			  "Transmission abort signal raised!\n");
		netdev_incr_stat(net, tx_errors);
		__spi_bitfc(priv->spi, ESTAT, ESTAT_TXABRT);
		goto out;
	}

	bytes = priv->npkt->len;
	consume_skb(priv->npkt);
	netdev_incr_stat(net, tx_packets);
	priv->net->stats.tx_bytes += bytes;

out:
	netif_wake_queue(priv->net);
}

static irqreturn_t enc28j60_hardirq(int irq, void *dev_id)
{
	struct enc28j60_priv *priv = dev_id;
	u8 eir_flags, pending;

	mutex_lock(&priv->lock);

	/* Disable interrupts */
	__spi_bitfc(priv->spi, EIE, EIE_INTIE);

	do {
		eir_flags = __spi_reg_read(priv->spi, EIR);
		eir_flags = eir_flags & (EIR_TXIF | EIR_TXERIF | EIR_RXERIF);

		if (eir_flags & (EIR_TXIF | EIR_TXERIF)) {
			enc28j60_tx_done(priv);
			__spi_bitfc(priv->spi, EIR, (EIR_TXIF | EIR_TXERIF));
		}
		if (eir_flags & EIR_RXERIF) {
			netdev_incr_stat(priv->net, rx_dropped);
			__spi_bitfc(priv->spi, EIR, EIR_RXERIF);
		}
		pending = enc28j60_rx(priv);
	} while (eir_flags || pending);

	__spi_bitfs(priv->spi, EIE, EIE_INTIE);

	mutex_unlock(&priv->lock);

	return IRQ_HANDLED;
}

// static void enc28j60_get_regs(struct net_device *net,
// 								  struct ethtool_regs *, void *)
// {
// 	rtnl_lock();
// 	// print_hex_dump(KERN_DEBUG, "", DUMP_PREFIX_OFFSET,
// 	// 			   16, 1, rx_data, 0x1FFF, true);
// 	rtnl_unlock();
// }


static int enc28j60_set_hw_addr(struct net_device *net)
{
	u8 addr[ETH_ALEN] = { MAADR1, MAADR2, MAADR3, MAADR4, MAADR5, MAADR6 };
	struct enc28j60_priv *priv = netdev_priv(net);
	int i;

	mutex_lock(&priv->lock);
	__spi_sel_bank(priv->spi, BANK3);
	for (i = 0; i < ETH_ALEN; i++)
		__spi_reg_write(priv->spi, addr[i], net->dev_addr[i]);
	mutex_unlock(&priv->lock);

	return 0;
}

static void enc28j60_hw_enable_reception(struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);
	u8 eie = EIE_PKTIE | EIE_INTIE | EIE_RXERIE | EIE_TXERIE | EIE_TXIE;

	/* EIE is initalized at all zeros state */
	spi_bitfs(priv->spi, EIE, eie);
	/* Finally set Enable Receive Enable bit */
	spi_bitfs(priv->spi, ECON1, ECON1_RXEN);

	priv->hw_up = true;
}

static void enc28j60_tx_work(struct work_struct *work)
{
	struct enc28j60_priv *priv =
		container_of(work, struct enc28j60_priv, tx_work);

	mutex_lock(&priv->lock);

	if (!priv->hw_up || unlikely(!priv->npkt))
		goto out;

	__spi_sel_bank(priv->spi, BANK0);

	/* Point to start and end of data, inclusive */
	__spi_w16(priv->spi, EWRPTL, TX_BUF_START);
	__spi_w16(priv->spi, ETXNDL, (TX_BUF_START + priv->npkt->len));

	/* Per Packet is configured in MACON3 */
	spi_fifo_write(priv->spi, 0x00, 1);

	/* TODO: Check if write succeeded */
	spi_fifo_write(priv->spi, priv->npkt->data, priv->npkt->len);

	__spi_bitfs(priv->spi, ECON1, ECON1_TXRST);
	__spi_bitfc(priv->spi, ECON1, ECON1_TXRST);

	/* Finally, start the transmission process.
	 * NOTE: If we wish to cancel the transmission,
	 * simply clear the TXRTS bit
	 */
	__spi_bitfs(priv->spi, ECON1, ECON1_TXRTS);

out:
	mutex_unlock(&priv->lock);
}

static netdev_tx_t enc28j60_xmit_pkt(struct sk_buff *skb,
				     struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	/* SPI is non-atomic, so we must hand the work
	 * to a workqueue or whatever else
	 */
	netif_stop_queue(net);

	priv->npkt = skb;
	schedule_work(&priv->tx_work);

	return NETDEV_TX_OK;
}

static int enc28j60_set_mac_addr(struct net_device *net, void *addr)
{
	int ret;

	ret = eth_mac_addr(net, addr);
	if (ret)
		return ret;
	return enc28j60_set_hw_addr(net);
}

static struct net_device_stats *enc28j60_get_stats(struct net_device *net)
{
	return &net->stats;
}

static void enc28j60_set_msglevel(struct net_device *net, u32 value)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	priv->msg_enable = value;
}

static u32 enc28j60_get_msglevel(struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	return priv->msg_enable;
}

static int enc28j60_open(struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	enc28j60_hw_enable_reception(net);
	netif_carrier_on(net);
	netif_start_queue(net);

	netif_dbg(priv, ifup, net, "Interface up\n");

	return 0;
}

static int enc28j60_close(struct net_device *net)
{
	struct enc28j60_priv *priv = netdev_priv(net);

	netif_stop_queue(net);
	priv->hw_up = false;

	netif_dbg(priv, ifdown, net, "Interface down\n");

	return 0;
}

static const struct ethtool_ops enc28j60_ethtool_ops = {
	.set_msglevel = enc28j60_set_msglevel,
	.get_msglevel = enc28j60_get_msglevel,
};

static const struct net_device_ops enc28j60_net_ops = {
	.ndo_open = enc28j60_open, /* HW ENABLE, INTERRUPT....  */
	.ndo_stop = enc28j60_close, /* HW OFF, STOP INT... */
	.ndo_start_xmit = enc28j60_xmit_pkt,
	.ndo_set_mac_address = enc28j60_set_mac_addr,
	.ndo_get_stats = enc28j60_get_stats,
};

static int enc28j60_probe(struct spi_device *spi)
{
	struct enc28j60_priv *priv;
	struct net_device *net;
	int ret;

	if (!(net = alloc_etherdev(sizeof(struct enc28j60_priv))))
		return -ENOMEM;

	enc28j60_soft_reset(spi);

	priv = netdev_priv(net);
	priv->net = net;
	priv->spi = spi;
	priv->msg_enable = netif_msg_init(debug_printk, NETIF_MSG_DEFAULT);
	priv->npkt_addr = RX_BUF_START;
	priv->full_duplex = true;
	priv->hw_up = false;
	SET_NETDEV_DEV(net, &spi->dev);
	INIT_WORK(&priv->tx_work, enc28j60_tx_work);
	spi_set_drvdata(spi, priv);
	net->netdev_ops = &enc28j60_net_ops;
	net->ethtool_ops = &enc28j60_ethtool_ops;
	net->needs_free_netdev = true;

	ret = devm_mutex_init(&spi->dev, &priv->lock);
	if (ret)
		goto out_free_netdev;

	enc28j60_hardware_init(net);

	if (device_get_ethdev_address(&spi->dev, net))
		eth_hw_addr_random(net);
	enc28j60_set_hw_addr(net);

	ret = request_threaded_irq(spi->irq, NULL /* no softirq */,
				   enc28j60_hardirq, IRQF_ONESHOT, _DEV_NAME,
				   priv);
	if (ret)
		goto out_free_netdev;

	priv->irq = spi->irq;
	net->irq = spi->irq;
	net->if_port = IF_PORT_10BASET;

	ret = register_netdev(net);
	if (ret) {
		netif_dbg(priv, probe, net, "failed to register netdev\n");
		goto out_free_irq;
	}

	netif_dbg(priv, probe, net, "module and interface: %s loaded\n",
		  net->name);

	return ret;

out_free_irq:
	free_irq(spi->irq, priv);
out_free_netdev:
	free_netdev(net);

	return ret;
}

static void enc28j60_remove(struct spi_device *spi)
{
	struct enc28j60_priv *priv = spi_get_drvdata(spi);

	spi_reg_write(spi, EIE, 0x00);
	free_irq(spi->irq, priv);
	netif_tx_disable(priv->net);
	cancel_work_sync(&priv->tx_work);
	unregister_netdev(priv->net);
}

static const struct spi_device_id enc28j60_id[] = { { "enc28j60", 0 }, {} };
MODULE_DEVICE_TABLE(spi, enc28j60_id);

static const struct of_device_id enc28j60_of_match[] = {
	{ .compatible = "microchip,enc28j60" },
	{}
};
MODULE_DEVICE_TABLE(of, enc28j60_of_match);

static struct spi_driver spi_enc28j60_drv = {
	.id_table = enc28j60_id,
	.probe = enc28j60_probe,
	.remove = enc28j60_remove,
	.driver = {
		.name = "enc28j60",
		.of_match_table = enc28j60_of_match,
	},
};
module_spi_driver(spi_enc28j60_drv);
module_param(debug_printk, bool, 0644);
MODULE_PARM_DESC(debug_printk, "Enable debug messages (default: false)");

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Roi L");
MODULE_DESCRIPTION("ENC28J60 Ethernet Driver");
