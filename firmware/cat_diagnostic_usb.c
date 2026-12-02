/* Private 0xFC bench channel: the 0x9B CLI whitelist and the CAT control pages.
 * Own cursor; never changes/consumes SteamVR's 0xff/GFR state.
 */
#pragma GCC optimize ("Oz") /* Cold feature control only, not RADIO/ACK. */
#include "cat_diagnostic_usb.h"
#include "cat_control.h"
#include "cat_runtime.h"
#include "stock_usb.h"

static uint32_t diagnostic_command;
static uint8_t diagnostic_response[64];

static bool equals(const uint8_t *text,uint32_t size,const char *wanted)
{
    uint32_t i=0;
    while(wanted[i]) { if(i>=size || text[i]!=(uint8_t)wanted[i]) return false; ++i; }
    return i==size;
}

bool cat_diagnostic_usb_set(const uint8_t *data)
{
    if(data[0]!=CAT_DIAGNOSTIC_REPORT_ID || data[2]>61) return false;
    uint32_t command=data[1],size=data[2];
    bool accepted=false;
    if(command==0x9b) {
        if(!size) accepted=true;
        else if(size>=4 && data[3]=='C' && data[4]=='L' && data[5]=='I' &&
                cat_runtime_maintenance_ready() && !cat_control_pending()) {
            const uint8_t *text=data+6; uint32_t n=size-3;
            if(equals(text,n,"getrr\n") || equals(text,n,"air_dump\n") || equals(text,n,"db_dump\n") ||
               equals(text,n,"air_stop\n") || equals(text,n,"air_start\n")
               )
                accepted=cli_command_write(text,n)==0;
        }
    } else if(cat_control_owns(command)) accepted=cat_control_set(command,data+3,size);
    if(accepted) diagnostic_command=command;
    return accepted;
}

bool cat_diagnostic_usb_get(const uint8_t **data,uint8_t *length)
{
    for(uint32_t i=0;i<64;++i) diagnostic_response[i]=0;
    if(diagnostic_command==0x9b) {
        diagnostic_response[1]=0x9b;
        diagnostic_response[2]=cli_response_read(diagnostic_response+3,60);
    } else {
        const uint8_t *source; uint8_t size;
        if(!cat_control_get(diagnostic_command,&source,&size) || size>64) return false;
        for(uint32_t i=0;i<size;++i) diagnostic_response[i]=source[i];
    }
    diagnostic_response[0]=CAT_DIAGNOSTIC_REPORT_ID;
    *data=diagnostic_response; *length=64;
    return true;
}
