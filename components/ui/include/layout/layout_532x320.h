#pragma once

/* Landscape 532x320: the Sunton 7" (800x480 scaled 3:2). It is the 480x320
 * layout - same cover, same faces - with the extra 52 columns given to the
 * text column and the footer. The meter, the rules and the progress bar
 * already follow TFT_WIDTH. */
#include "layout_480x320.h"

#define UI_532_EXTRA 52

/* The column beside the cover: names, stream readings, FM text. */
#undef UI_SRC_TEXT_W
#define UI_SRC_TEXT_W (288 + UI_532_EXTRA)

/* Seven source marks spread over the wider column: 6 * 50 + 36 = 336. */
#undef UI_SRC_SOURCE_PITCH
#define UI_SRC_SOURCE_PITCH 50

/* The volume group stays against the right edge. */
#undef UI_SRC_LIKE_X
#define UI_SRC_LIKE_X (200 + UI_532_EXTRA / 2)
#undef UI_SRC_VOLUME_ICON_X
#define UI_SRC_VOLUME_ICON_X (302 + UI_532_EXTRA)
#undef UI_SRC_BT_ICON_X
#define UI_SRC_BT_ICON_X (284 + UI_532_EXTRA)
#undef UI_SRC_VOLUME_BAR_X
#define UI_SRC_VOLUME_BAR_X (328 + UI_532_EXTRA)
#undef UI_SRC_VOLUME_TEXT_X
#define UI_SRC_VOLUME_TEXT_X (432 + UI_532_EXTRA)

#undef UI_SET_BAND_ADDRESS_W
#define UI_SET_BAND_ADDRESS_W (300 + UI_532_EXTRA)
