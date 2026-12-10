// SPDX-License-Identifier: MIT

/**
 * @file cdefs.h
 * @brief The BSD attribute shorthands the ST HAL expects the C library's
 *        headers to bring along, as newlib's string.h does.
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef SYS_CDEFS_H
#define SYS_CDEFS_H

#define __unused __attribute__((__unused__))

#endif // SYS_CDEFS_H
