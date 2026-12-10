// SPDX-License-Identifier: MIT

/**
 * @file splash.h
 * @brief Boot logo and status line on the panel.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef SPLASH_H
#define SPLASH_H

/* Reads the blob from NAND and paints the logo.  Quiet on the panel and
 * noisy on the UART when the blob is unreadable: a boot without a picture
 * is still a boot. */
void splash_init(void);

/* Replaces the status line under the logo.  Does nothing until
 * splash_init() has found the blob. */
void splash_status(const char *s);

#endif // SPLASH_H

// end file splash.h
