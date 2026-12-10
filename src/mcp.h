// SPDX-License-Identifier: MIT

/**
 * @file mcp.h
 * @brief MCP23x17 I2C GPIO expander
 * @author Jakob Kastelic
 * @copyright 2026 Stanford Research Systems, Inc.
 */

#ifndef MCP_H
#define MCP_H

#include <stdbool.h>

enum mcp_pin {
   MCP_PIN_0 = 0,
   MCP_PIN_1,
   MCP_PIN_2,
   MCP_PIN_3,
   MCP_PIN_4,
   MCP_PIN_5,
   MCP_PIN_6,
   MCP_PIN_7,
   MCP_PIN_8,
   MCP_PIN_9,
   MCP_PIN_10,
   MCP_PIN_11,
   MCP_PIN_12,
   MCP_PIN_13,
   MCP_PIN_14,
   MCP_PIN_15,
};

void mcp_init(void);
void mcp_set_pin_mode(enum mcp_pin pin, bool is_output);
void mcp_pin_write(enum mcp_pin pin, bool is_high);

#endif // MCP_H

// end file mcp.h
