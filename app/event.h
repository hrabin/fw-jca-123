#ifndef EVENT_H
#define EVENT_H

#include "type.h"
#include "rtc_type.h"
#include "buf.h"

#define EVENT_USER_NONE 0xFFFF

enum {
    EVENT_ID_BOOT_UP,
    EVENT_ID_SHUT_DOWN,
    EVENT_ID_POWER_FAIL,
    EVENT_ID_POWER_RECOVERY,
    EVENT_ID_LO_BATT,
    EVENT_ID_LO_BATT_RECOVERY,
    EVENT_ID_SET,
    EVENT_ID_UNSET,
    EVENT_ID_ALARM,
    EVENT_ID_ALARM_CANCEL,
    EVENT_ID_ALARM_TIMEOUT,
    EVENT_ID_FAULT,
    EVENT_ID_FAULT_RECOVERY,
    EVENT_ID_JAMMING_ACT,
    EVENT_ID_JAMMING_DACT,
    EVENT_ID_TRACKING,     // tracker position report (not via event_task)

    EVENT_ID_SIZE
};
typedef u8 event_id_e;

enum {
    EVENT_SOURCE_UNKNOWN = 0,
    EVENT_SOURCE_UNIT,
    EVENT_SOURCE_KEY,
    EVENT_SOURCE_DOOR,
    EVENT_SOURCE_INPUT1,
    EVENT_SOURCE_INPUT2,
    EVENT_SOURCE_INPUT3,
    EVENT_SOURCE_SHOCK,
    EVENT_SOURCE_LOCK,
    EVENT_SOURCE_CELL,
    EVENT_SOURCE_BATTERY,
    EVENT_SOURCE_ADMIN,
    EVENT_SOURCE_USER1,
    EVENT_SOURCE_USER2,
    EVENT_SOURCE_USER3,
    EVENT_SOURCE_USER4,
    EVENT_SOURCE_RF1,      // wireless peripheries (RF receiver)
    EVENT_SOURCE_RF2,
    EVENT_SOURCE_RF3,
    EVENT_SOURCE_RF4,
    EVENT_SOURCE_RF5,
    EVENT_SOURCE_RF6,
    EVENT_SOURCE_RF7,
    EVENT_SOURCE_RF8,

    EVENT_SOURCE_SIZE
};
typedef u8 event_source_e;

enum {
    EVENT_CHANNEL_UNIT,
    EVENT_CHANNEL_IO,
    EVENT_CHANNEL_RF,
    EVENT_CHANNEL_SMS,
    EVENT_CHANNEL_CALL,
    EVENT_CHANNEL_DATA,
    EVENT_CHANNEL_UART,    // local console
    EVENT_CHANNEL_BLE,     // BLE command channel
    EVENT_CHANNEL_UNKNOWN, // record stored before the channel was tracked

    EVENT_CHANNEL_SIZE
};
typedef u8 event_channel_e;

enum {
    EVENT_GROUP_ALARM,
    EVENT_GROUP_FAULT,
    EVENT_GROUP_CONTROL,
    EVENT_GROUP_INFO,
};
typedef u8 event_group_e;

enum {
    EVENT_PRIO_LO,
    EVENT_PRIO_STD,
    EVENT_PRIO_HI,
};

typedef u8 event_prio_e;

typedef u32 event_cnt_t;

// Event memory record format. The fields up to `source` are the original layout;
// `channel` and the two trailing markers were appended. A record is only trusted
// to carry a channel when both markers match — anything else (a slot written by
// older firmware, or a slot whose bytes were never ours) is reported as
// EVENT_CHANNEL_UNKNOWN instead of passing a random byte off as a channel.
#define EVENT_RECORD_VERSION 1
#define EVENT_RECORD_MAGIC   0x5AA5

// Size of one record in event memory. The slot is 64 B; keep the record inside
// it and keep the value explicit, so the stored format does not silently follow
// sizeof(event_t) around.
#define EVENT_RECORD_SIZE    (16)

typedef struct
{
    event_cnt_t cnt;
    rtc_t time;
    event_id_e id;
    event_source_e source;
    event_channel_e channel; // communication channel the event came through
    u8 version;              // EVENT_RECORD_VERSION
    u16 magic;               // EVENT_RECORD_MAGIC
} event_t;

bool event_init(void);
void event_set_cnt(event_cnt_t cnt);
event_cnt_t event_cnt_get(void); // number of events created so far
bool event_valid(event_t *e);
const ascii *event_channel_name(event_channel_e ch);
bool event_create_ext (event_id_e e, event_source_e s, event_channel_e ch, rtc_t *event_time);
bool event_create (event_id_e e, event_source_e s);
void event_task(void);
void event_description(buf_t *buf, event_t *e);
void event_comm_task(void);

#endif // ! EVENT_H

