// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * DirtyJTAG adapter driver (https://github.com/dirtyjtag/DirtyJTAG)
 *
 * Copyright (C) 2020 Jean THOMAS <pub0@git.jeanthomas.me>
 *
 * Derived from the original driver src/jtag/drivers/dirtyjtag.c in
 * https://github.com/jeanthom/openocd-dirtyjtag, commit 569944a0
 * ("Remove unused write TMS function", 2020-03-29). Updated to the current
 * OpenOCD API and checked against the command protocol in the DirtyJTAG
 * firmware (src/cmd.c). See README-dirtyJtag.md for the list of changes.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <jtag/interface.h>
#include <jtag/commands.h>
#include <helper/log.h>
#include "libusb_helper.h"

#define DIRTYJTAG_VID		0x1209
#define DIRTYJTAG_PID		0xC0CA
#define DIRTYJTAG_EP_OUT	0x01
#define DIRTYJTAG_EP_IN		0x82
#define DIRTYJTAG_TIMEOUT_MS	1000
#define DIRTYJTAG_PACKET_SIZE	64
#define DIRTYJTAG_MAX_KHZ	1500

/* Commands */
#define CMD_STOP	0x00
#define CMD_FREQ	0x02
#define CMD_XFER	0x03
#define CMD_SETSIG	0x04
#define CMD_CLK		0x06

/* Command modifiers */
#define CLK_READOUT	0x80
#define XFER_EXTEND_LENGTH	0x40	/* length byte is offset by 256 bits */

/* Signals */
#define SIG_TDI		(1 << 2)
#define SIG_TMS		(1 << 4)
#define SIG_TRST	(1 << 5)
#define SIG_SRST	(1 << 6)

/*
 * One XFER command carries 2 header bytes plus the data bytes, and the whole
 * command must fit in a single USB packet.
 */
#define XFER_MAX_BYTES	(DIRTYJTAG_PACKET_SIZE - 2)
#define XFER_MAX_BITS	(XFER_MAX_BYTES * 8)

static struct libusb_device_handle *usb_handle;
static uint8_t tx_buf[DIRTYJTAG_PACKET_SIZE];
static unsigned int tx_len;
static int queue_status;

static uint8_t swap_bits(uint8_t x)
{
	x = (x >> 4) | (x << 4);
	x = ((x & 0xcc) >> 2) | ((x & 0x33) << 2);
	x = ((x & 0xaa) >> 1) | ((x & 0x55) << 1);
	return x;
}

/* Send the pending commands and, if rx_len > 0, read back the response. */
static int dirtyjtag_flush(uint8_t *rx, unsigned int rx_len)
{
	int transferred = 0;
	int ret;

	if (tx_len == 0)
		return ERROR_OK;

	/* A short packet is terminated by CMD_STOP, a full one ends by itself */
	if (tx_len < sizeof(tx_buf))
		tx_buf[tx_len++] = CMD_STOP;

	ret = jtag_libusb_bulk_write(usb_handle, DIRTYJTAG_EP_OUT,
			(char *)tx_buf, tx_len, DIRTYJTAG_TIMEOUT_MS, &transferred);
	tx_len = 0;
	if (ret != ERROR_OK || transferred <= 0) {
		LOG_ERROR("dirtyjtag: USB write failed");
		return ERROR_JTAG_DEVICE_ERROR;
	}

	if (rx_len == 0)
		return ERROR_OK;

	ret = jtag_libusb_bulk_read(usb_handle, DIRTYJTAG_EP_IN, (char *)rx,
			rx_len, DIRTYJTAG_TIMEOUT_MS, &transferred);
	if (ret != ERROR_OK || (unsigned int)transferred != rx_len) {
		LOG_ERROR("dirtyjtag: USB read failed (%d of %u bytes)", transferred, rx_len);
		return ERROR_JTAG_DEVICE_ERROR;
	}

	return ERROR_OK;
}

static void dirtyjtag_queue(const uint8_t *cmd, unsigned int len)
{
	/* Keep one byte free for the CMD_STOP terminator */
	if (tx_len + len + 1 > sizeof(tx_buf)) {
		int ret = dirtyjtag_flush(NULL, 0);
		if (ret != ERROR_OK)
			queue_status = ret;
	}
	memcpy(&tx_buf[tx_len], cmd, len);
	tx_len += len;
}

/* Clock 'count' TCK pulses with constant TMS/TDI. Optionally return TDO. */
static int dirtyjtag_clk(unsigned int count, bool tms, bool tdi, bool readout, bool *tdo)
{
	while (count > 0) {
		unsigned int n = count > 255 ? 255 : count;
		bool last = (count == n);
		uint8_t cmd[3] = {
			CMD_CLK | ((readout && last) ? CLK_READOUT : 0),
			(tms ? SIG_TMS : 0) | (tdi ? SIG_TDI : 0),
			n
		};

		dirtyjtag_queue(cmd, sizeof(cmd));
		count -= n;

		if (readout && last) {
			uint8_t rx;
			int ret = dirtyjtag_flush(&rx, 1);
			if (ret != ERROR_OK)
				return ret;
			*tdo = rx != 0;
		}
	}
	return ERROR_OK;
}

static void dirtyjtag_set_signals(uint8_t mask, uint8_t value)
{
	uint8_t cmd[3] = { CMD_SETSIG, mask, value };

	dirtyjtag_queue(cmd, sizeof(cmd));
}

/* Clock out a sequence of TMS bits (LSB first), TDI low. */
static void dirtyjtag_tms_seq(const uint8_t *bits, unsigned int num_bits)
{
	unsigned int i = 0;

	while (i < num_bits) {
		bool tms = (bits[i / 8] >> (i % 8)) & 1;
		unsigned int run = 1;

		while (i + run < num_bits &&
				(bool)((bits[(i + run) / 8] >> ((i + run) % 8)) & 1) == tms)
			run++;

		int ret = dirtyjtag_clk(run, tms, false, false, NULL);
		if (ret != ERROR_OK)
			queue_status = ret;
		i += run;
	}
}

static void dirtyjtag_state_move(unsigned int skip)
{
	uint8_t tms_scan = tap_get_tms_path(tap_get_state(), tap_get_end_state());
	unsigned int tms_count = tap_get_tms_path_len(tap_get_state(), tap_get_end_state());

	if (tms_count > skip)
		dirtyjtag_tms_seq(&(uint8_t){ tms_scan >> skip }, tms_count - skip);

	tap_set_state(tap_get_end_state());
}

static void dirtyjtag_path_move(struct pathmove_command *cmd)
{
	uint8_t *tms = calloc(DIV_ROUND_UP(cmd->num_states, 8), 1);

	if (!tms) {
		queue_status = ERROR_FAIL;
		return;
	}

	for (unsigned int i = 0; i < cmd->num_states; i++) {
		if (tap_state_transition(tap_get_state(), true) == cmd->path[i]) {
			tms[i / 8] |= 1 << (i % 8);
		} else if (tap_state_transition(tap_get_state(), false) != cmd->path[i]) {
			LOG_ERROR("BUG: %s -> %s isn't a valid TAP transition",
				tap_state_name(tap_get_state()), tap_state_name(cmd->path[i]));
			queue_status = ERROR_JTAG_QUEUE_FAILED;
			free(tms);
			return;
		}
		tap_set_state(cmd->path[i]);
	}

	dirtyjtag_tms_seq(tms, cmd->num_states);
	free(tms);
	tap_set_end_state(tap_get_state());
}

static void dirtyjtag_runtest(unsigned int num_cycles, enum tap_state end_state)
{
	if (tap_get_state() != TAP_IDLE) {
		tap_set_end_state(TAP_IDLE);
		dirtyjtag_state_move(0);
	}

	int ret = dirtyjtag_clk(num_cycles, false, false, false, NULL);
	if (ret != ERROR_OK)
		queue_status = ret;

	tap_set_end_state(end_state);
	if (tap_get_state() != end_state)
		dirtyjtag_state_move(0);
}

/*
 * Shift scan_size bits. All bits but the last are shifted with TMS low using
 * XFER commands; the last one is clocked with TMS high (leaving the SHIFT
 * state) and its TDO value read with CLK|READOUT.
 */
static int dirtyjtag_scan(bool ir_scan, enum scan_type type, uint8_t *buffer, unsigned int scan_size)
{
	enum tap_state saved_end_state = tap_get_end_state();
	unsigned int last = scan_size - 1;
	bool last_tdi = (buffer[last / 8] >> (last % 8)) & 1;
	unsigned int done = 0;
	bool last_tdo;
	int ret;

	if (!((!ir_scan && tap_get_state() == TAP_DRSHIFT) ||
			(ir_scan && tap_get_state() == TAP_IRSHIFT))) {
		tap_set_end_state(ir_scan ? TAP_IRSHIFT : TAP_DRSHIFT);
		dirtyjtag_state_move(0);
		tap_set_end_state(saved_end_state);
	}

	while (done < last) {
		unsigned int bits = MIN(last - done, XFER_MAX_BITS);
		unsigned int bytes = DIV_ROUND_UP(bits, 8);
		uint8_t cmd[DIRTYJTAG_PACKET_SIZE];
		uint8_t rx[XFER_MAX_BYTES];

		/* Chunks start on a byte boundary: XFER_MAX_BITS is a multiple of 8 */
		cmd[0] = CMD_XFER;
		cmd[1] = bits;
		if (bits > 255) {
			cmd[0] |= XFER_EXTEND_LENGTH;
			cmd[1] = bits - 256;
		}

		for (unsigned int i = 0; i < bytes; i++)
			cmd[2 + i] = (type == SCAN_IN) ? 0 : swap_bits(buffer[done / 8 + i]);

		dirtyjtag_queue(cmd, 2 + bytes);
		ret = dirtyjtag_flush(rx, bytes);
		if (ret != ERROR_OK)
			return ret;

		if (type != SCAN_OUT) {
			for (unsigned int i = 0; i < bytes; i++)
				buffer[done / 8 + i] = swap_bits(rx[i]);
		}
		done += bits;
	}

	/* Leave the SHIFT state with the last bit, unless that is the end state */
	bool leave = tap_get_state() != tap_get_end_state();

	ret = dirtyjtag_clk(1, leave, last_tdi, true, &last_tdo);
	if (ret != ERROR_OK)
		return ret;
	if (type != SCAN_OUT) {
		if (last_tdo)
			buffer[last / 8] |= 1 << (last % 8);
		else
			buffer[last / 8] &= ~(1 << (last % 8));
	}

	/* The first TMS transition of the path to end_state was the last bit */
	if (leave)
		dirtyjtag_state_move(1);

	return ERROR_OK;
}

static int dirtyjtag_execute_queue(struct jtag_command *cmd_queue)
{
	struct jtag_command *cmd;
	int retval = ERROR_OK;

	queue_status = ERROR_OK;

	for (cmd = cmd_queue; cmd; cmd = cmd->next) {
		switch (cmd->type) {
		case JTAG_RESET: {
			int trst = cmd->cmd.reset->trst;
			int srst = cmd->cmd.reset->srst;
			uint8_t mask = 0, value = 0;

			LOG_DEBUG_IO("reset trst: %i srst %i", trst, srst);
			if (trst == 1 || (srst == 1 && (jtag_get_reset_config() & RESET_SRST_PULLS_TRST)))
				tap_set_state(TAP_RESET);

			/* TRST and SRST are active low: asserted = driven low */
			if (trst == 0 || trst == 1) {
				mask |= SIG_TRST;
				if (!trst)
					value |= SIG_TRST;
			}
			if (srst == 0 || srst == 1) {
				mask |= SIG_SRST;
				if (!srst)
					value |= SIG_SRST;
			}
			if (mask)
				dirtyjtag_set_signals(mask, value);
			break;
		}
		case JTAG_RUNTEST:
			LOG_DEBUG_IO("runtest %i cycles, end in %s", cmd->cmd.runtest->num_cycles,
				tap_state_name(cmd->cmd.runtest->end_state));
			dirtyjtag_runtest(cmd->cmd.runtest->num_cycles, cmd->cmd.runtest->end_state);
			break;

		case JTAG_STABLECLOCKS: {
			int ret = dirtyjtag_clk(cmd->cmd.stableclocks->num_cycles,
					tap_get_state() == TAP_RESET, false, false, NULL);
			if (ret != ERROR_OK)
				queue_status = ret;
			break;
		}
		case JTAG_TLR_RESET:
			LOG_DEBUG_IO("statemove end in %s", tap_state_name(cmd->cmd.statemove->end_state));
			tap_set_end_state(cmd->cmd.statemove->end_state);
			dirtyjtag_state_move(0);
			break;

		case JTAG_PATHMOVE:
			LOG_DEBUG_IO("pathmove: %i states", cmd->cmd.pathmove->num_states);
			dirtyjtag_path_move(cmd->cmd.pathmove);
			break;

		case JTAG_SCAN: {
			uint8_t *buffer;
			int scan_size = jtag_build_buffer(cmd->cmd.scan, &buffer);

			LOG_DEBUG_IO("%s scan, %i bits, end in %s",
				cmd->cmd.scan->ir_scan ? "IR" : "DR", scan_size,
				tap_state_name(cmd->cmd.scan->end_state));

			tap_set_end_state(cmd->cmd.scan->end_state);
			int ret = dirtyjtag_scan(cmd->cmd.scan->ir_scan, jtag_scan_type(cmd->cmd.scan),
					buffer, scan_size);
			if (ret != ERROR_OK)
				queue_status = ret;
			else if (jtag_read_buffer(buffer, cmd->cmd.scan) != ERROR_OK)
				retval = ERROR_JTAG_QUEUE_FAILED;
			free(buffer);
			break;
		}
		case JTAG_SLEEP:
			LOG_DEBUG_IO("sleep %" PRIu32, cmd->cmd.sleep->us);
			/* Commands must reach the target before the delay starts */
			if (dirtyjtag_flush(NULL, 0) != ERROR_OK)
				queue_status = ERROR_JTAG_DEVICE_ERROR;
			jtag_sleep(cmd->cmd.sleep->us);
			break;

		case JTAG_TMS:
			LOG_DEBUG_IO("TMS: %u bits", cmd->cmd.tms->num_bits);
			dirtyjtag_tms_seq(cmd->cmd.tms->bits, cmd->cmd.tms->num_bits);
			break;

		default:
			LOG_ERROR("BUG: unknown JTAG command type 0x%X", cmd->type);
			return ERROR_JTAG_QUEUE_FAILED;
		}

		if (queue_status != ERROR_OK)
			break;
	}

	if (queue_status == ERROR_OK)
		queue_status = dirtyjtag_flush(NULL, 0);
	tx_len = 0;

	return queue_status != ERROR_OK ? queue_status : retval;
}

static int dirtyjtag_speed(int khz)
{
	uint8_t cmd[3] = { CMD_FREQ, khz >> 8, khz & 0xff };

	dirtyjtag_queue(cmd, sizeof(cmd));
	return dirtyjtag_flush(NULL, 0);
}

static int dirtyjtag_khz(int khz, int *jtag_speed)
{
	if (khz == 0) {
		LOG_ERROR("RCLK not supported");
		return ERROR_FAIL;
	}

	*jtag_speed = MIN(khz, DIRTYJTAG_MAX_KHZ);
	return ERROR_OK;
}

static int dirtyjtag_speed_div(int speed, int *khz)
{
	*khz = speed;
	return ERROR_OK;
}

static int dirtyjtag_init(void)
{
	const uint16_t vids[] = { DIRTYJTAG_VID, 0 };
	const uint16_t pids[] = { DIRTYJTAG_PID, 0 };

	if (jtag_libusb_open(vids, pids, NULL, &usb_handle, NULL) != ERROR_OK) {
		LOG_ERROR("dirtyjtag: device not found (vid=%04x, pid=%04x)",
			DIRTYJTAG_VID, DIRTYJTAG_PID);
		return ERROR_JTAG_INIT_FAILED;
	}

	if (libusb_claim_interface(usb_handle, 0) != 0) {
		LOG_ERROR("dirtyjtag: unable to claim USB interface");
		jtag_libusb_close(usb_handle);
		usb_handle = NULL;
		return ERROR_JTAG_INIT_FAILED;
	}

	tx_len = 0;
	return ERROR_OK;
}

static int dirtyjtag_quit(void)
{
	if (usb_handle) {
		libusb_release_interface(usb_handle, 0);
		jtag_libusb_close(usb_handle);
		usb_handle = NULL;
	}
	return ERROR_OK;
}

static struct jtag_interface dirtyjtag_interface = {
	.supported = DEBUG_CAP_TMS_SEQ,
	.execute_queue = dirtyjtag_execute_queue,
};

struct adapter_driver dirtyjtag_adapter_driver = {
	.name = "dirtyjtag",
	.transport_ids = TRANSPORT_JTAG,
	.transport_preferred_id = TRANSPORT_JTAG,

	.init = dirtyjtag_init,
	.quit = dirtyjtag_quit,
	.speed = dirtyjtag_speed,
	.khz = dirtyjtag_khz,
	.speed_div = dirtyjtag_speed_div,

	.jtag_ops = &dirtyjtag_interface,
};
