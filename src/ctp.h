// SPDX-License-Identifier: MIT

/**
 * @file ctp.h
 * @brief CTP touch control (GT911).
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef CTP_H
#define CTP_H

#include "board.h"

#include <stdint.h>

void ctp_init(void);

/* 1 if the panel has been touched since the last call. */
int ctp_touched(void);

/* Touch INT handlers; board.h aliases these to the EXTIn_IRQHandler names
 * referenced by the vector table. */
void ctp_irqhandler(void);
void ctp_unused(void);

#endif // CTP_H
