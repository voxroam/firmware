/*
 * Board identity accessor. OMI_BOARD_NAME comes from the selected board target (omi_board.h),
 * whose OMI_BOARD_<name> macro is defined PRIVATE to this component — so the application cannot
 * read it directly and asks through this port. Front-end-agnostic (unlike audio_i2s.c).
 */
#include "omi_port_esp32s3.h"
#include "omi_board.h"

const char *omi_esp32s3_board_name(void)
{
    return OMI_BOARD_NAME;
}
