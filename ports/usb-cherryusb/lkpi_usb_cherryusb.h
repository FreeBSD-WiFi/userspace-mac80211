/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * lkpi_usb_cherryusb.h - the CherryUSB-backed USB seam adapter's geometry and
 * counters.
 *
 * This is the direct counterpart of ports/libusb: the same lkpi_usb_be_ops
 * contract, but submit/kill/control are mapped straight onto the imported
 * CherryUSB host stack (usbh_submit_urb/usbh_kill_urb/usbh_control_transfer)
 * and the completion is delivered from the controller's completion context.
 * The seam contract itself lives in lkpi_usb_backend.h and is not duplicated
 * here.
 *
 * The header carries only what a bring-up and the throughput case read: the
 * compiled stage geometry and the named counters. They separate "the adapter
 * refused work" (a geometry/pool problem) from "the transfer left and nothing
 * completed" (a controller/device problem), which is the first split a stalled
 * data path needs.
 */
#ifndef LKPI_USB_CHERRYUSB_H
#define LKPI_USB_CHERRYUSB_H

#include <stdint.h>

/* One staged transfer's bytes. The ceiling must cover the widest single
 * transfer the image's driver moves. rtw88 submits a 32768-byte bulk-IN
 * buffer (RTW_USB_MAX_RECVBUF_SZ) and up to 20480 bytes of aggregated
 * bulk-OUT, so the throughput image raises this to 32768. A transfer larger
 * than a stage slot is refused for good (the refusal names itself once), never
 * served from the heap. */
#ifndef CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE
#define CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE	4096
#endif

/* Staging slots: one per concurrent transfer that needs a bounce buffer. */
#ifndef CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS
#define CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS	16
#endif

/* Transfer slots: one per engine transfer in flight plus the synchronous
 * lane's concurrency. */
#ifndef CONFIG_LKPI_USB_CHERRYUSB_SLOTS
#define CONFIG_LKPI_USB_CHERRYUSB_SLOTS	16
#endif

struct lkpi_usb_chusb_stats {
	unsigned int	submits;		/* submits handed to the stack */
	unsigned int	kills;			/* kill calls */
	unsigned int	control_transfers;	/* synchronous control transfers */
	unsigned int	completed;		/* completions delivered to the seam */
	unsigned int	complete_dropped;	/* a second completion for one transfer */
	unsigned int	refused;		/* malformed/refused requests */
	unsigned int	kill_translated;	/* HCD shutdown rewritten as cancelled */
	unsigned int	stage_staged;		/* transfers that took a stage slot */
	unsigned int	stage_passthrough;	/* already inside the window */
	unsigned int	stage_overflow;		/* request larger than a slot: refused */
	unsigned int	stage_exhausted;	/* no free stage slot: refused */
	unsigned int	slots_exhausted;	/* no free transfer slot: refused */
	unsigned int	zlp_added;		/* OUTs that got a zero-length delimiter */
	unsigned int	zero_packet_ignored;	/* ZLP asked for but not required */
	/* Bulk traffic split by direction: a receive count that freezes while
	 * the transmit side is still moving is a different finding from both
	 * directions stopping together. */
	unsigned int	rx_completes;
	unsigned int	rx_errors;
	unsigned int	tx_completes;
	unsigned int	tx_errors;
	int		rx_last_err;
	int		tx_last_err;
	unsigned int	rx_last_len;
	unsigned int	tx_last_len;
	/* In-flight bulk transfers per direction, for the stall classifier. */
	unsigned int	active_in;
	unsigned int	active_out;
	/* Cumulative bulk bytes, same role as the libusb backend's bytes_in /
	 * bytes_out: a completion count can move while no data does (a ZLP or
	 * a recovery handoff), and the throughput case needs the byte delta. */
	unsigned long long	rx_bytes;
	unsigned long long	tx_bytes;
	/* Compiled geometry, filled by the getter. */
	unsigned int	stage_size;
	unsigned int	stage_slots;
};

void lkpi_usb_cherryusb_stats(struct lkpi_usb_chusb_stats *out);

/*
 * The F10 URB transition ledger (WIFI_URBPROBE). The direct backend's fatal was
 * a KPI list poison inside usb_unanchor_urb/__list_del, so the last transitions
 * of each slot are the only first site. Records are written from the completion
 * context and the submit/kill tasks; the dump is deliberately lock-free (the
 * fault context must not take a mutex) and reads the newest max events.
 *
 * Kinds, in one completion cycle's order:
 *   ALLOC(0)    a transfer slot was handed out
 *   SUBMIT(1)   usbh_submit_urb() returned; status = its return code
 *   CB(2)       the completion wrapper entered (status = raw nbytes)
 *   DELIVER(3)  the engine completion was called (status = final error)
 *   KILL(4)     a kill was requested (status = usbh_kill_urb return, second
 *               event for the same transfer when it returns)
 *   REFUSE(5)   a submit was refused before/at the stack
 *   DUP(6)      a completion for an already-delivered slot was dropped
 *   RELEASE(7)  a slot was put back (status = 0)
 */
struct lkpi_chu_urb_ev {
	uint32_t	seq;
	uint8_t		kind;
	uint8_t		slot;
	uint8_t		dir;
	uint8_t		ep;
	uint32_t	len;
	int		status;
	const void	*be;
};

/* A fault-context slot read: no lock, no dereference of be. */
struct lkpi_chu_slot_row {
	unsigned int	slot;
	int		in_use;
	int		delivered;
	int		kill_in_flight;
	int		active_counted;
	int		is_in;
	unsigned int	ep;
	uint32_t	user_len;
	const void	*be;
};

/* Both return the number copied (newest max, oldest first); 0 when the arm is
 * off or the adapter is not initialised. */
int lkpi_chu_urb_ev_dump(struct lkpi_chu_urb_ev *out, int max);
int lkpi_chu_slot_rows_raw(struct lkpi_chu_slot_row *out, int max);

/* Install the adapter's be_ops and validate the stage layout. Call once, after
 * the engine is initialised and before the first transfer/enumeration. */
void lkpi_usb_cherryusb_init(void);

#endif /* LKPI_USB_CHERRYUSB_H */
