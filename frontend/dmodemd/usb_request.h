/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    usb_request.h - a USB control transfer's bmRequestType from
 *                    libusb's three enums
 *
 *    C++26 refuses | between two different enums, and libusb gives the
 *    type, the recipient and the direction as three enums.
 *
 */
#ifndef DMODEM_USB_REQUEST_H
#define DMODEM_USB_REQUEST_H

#include <cstdint>

#include <libusb.h>

/* bmRequestType: type t, recipient r, direction d (LIBUSB_ENDPOINT_OUT
   if not given) */
constexpr uint8_t usb_request(libusb_request_type t,
			      libusb_request_recipient r,
			      libusb_endpoint_direction d =
				      LIBUSB_ENDPOINT_OUT)
{
	return static_cast<uint8_t>(static_cast<unsigned>(t) |
				    static_cast<unsigned>(r) |
				    static_cast<unsigned>(d));
}

#endif
