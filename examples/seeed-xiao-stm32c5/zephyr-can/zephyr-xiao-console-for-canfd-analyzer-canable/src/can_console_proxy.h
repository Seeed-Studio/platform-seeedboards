/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Example-local CAN device used to observe CANnectivity traffic for the UI.
 */

#ifndef CAN_CONSOLE_PROXY_H
#define CAN_CONSOLE_PROXY_H

#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Get the CAN console proxy device.
 *
 * The proxy is initialized automatically after the real CAN controller during
 * kernel device initialization. It forwards all CAN operations to the board's
 * zephyr,canbus device while feeding the UI data provider.
 *
 * @return Proxy CAN device pointer.
 */
const struct device *can_console_proxy_get(void);

#ifdef __cplusplus
}
#endif

#endif /* CAN_CONSOLE_PROXY_H */
