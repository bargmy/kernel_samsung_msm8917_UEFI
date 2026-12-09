/** @file
  Physical framebuffer layout shared by the J250F GOP and CPU1 monitor.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef J250F_FRAME_BUFFER_H_
#define J250F_FRAME_BUFFER_H_

#define J250F_PANEL_BASE           0xA8001000U
#define J250F_SHADOW_BASE          0xA8500000U
#define J250F_SHADOW_SIZE          0x00200000U
#define J250F_SHADOW_WIDTH         540U
#define J250F_SHADOW_HEIGHT        960U
#define J250F_FRAME_MARKER_MAGIC   0x31424657U /* "WFB1" */
#define J250F_FRAME_DIRECT_MAGIC   0x32424657U /* "WFB2" */
#define J250F_FRAME_MARKER_ADDRESS (J250F_SHADOW_BASE + J250F_SHADOW_SIZE - 8U)

#endif
