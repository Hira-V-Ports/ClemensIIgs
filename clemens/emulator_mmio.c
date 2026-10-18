#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clem_disk.h"
#include "clem_mem.h"
#include "clem_mmio_defs.h"

#include "emulator_mmio.h"

#include "clem_debug.h"
#include "clem_device.h"
#include "clem_drive.h"
#include "clem_scc.h"
#include "clem_util.h"
#include "clem_vgc.h"


#define ANSI_COLOR_RED     "\x1b[31m"
#define ANSI_COLOR_GREEN   "\x1b[32m"
#define ANSI_COLOR_YELLOW  "\x1b[33m"
#define ANSI_COLOR_BLUE    "\x1b[34m"
#define ANSI_COLOR_MAGENTA "\x1b[35m"
#define ANSI_COLOR_CYAN    "\x1b[36m"
#define ANSI_COLOR_RESET   "\x1b[0m"

#if !defined(HIRAV) /* Hira-V: unused here (64 KiB of zeros in the image) */
static uint8_t s_empty_ram[CLEM_IIGS_BANK_SIZE];
#endif

static const char *s_drive_names[] = {
    "ClemensDisk 3.5 D1",
    "ClemensDisk 3.5 D2",
    "ClemensDisk 5.25 D1",
    "ClemensDisk 5.25 D2",
};

struct ClemensDrive *clemens_drive_get(ClemensMMIO *mmio, enum ClemensDriveType drive_type) {
    struct ClemensDrive *drive;
    switch (drive_type) {
    case kClemensDrive_3_5_D1:
        drive = &mmio->active_drives.slot5[0];
        break;
    case kClemensDrive_3_5_D2:
        drive = &mmio->active_drives.slot5[1];
        break;
    case kClemensDrive_5_25_D1:
        drive = &mmio->active_drives.slot6[0];
        break;
    case kClemensDrive_5_25_D2:
        drive = &mmio->active_drives.slot6[1];
        break;
    default:
        drive = NULL;
        break;
    }
    return drive;
}

struct ClemensSmartPortUnit *clemens_smartport_unit_get(ClemensMMIO *mmio, unsigned unit_index) {
    if (unit_index >= CLEM_SMARTPORT_DRIVE_LIMIT)
        return NULL;
    return &mmio->active_drives.smartport[unit_index];
}

//  TODO:
//  1. 'disk' is no longer passed in
//  2. assign and eject no longer take a disk pointer
//  3. drive->has_disk determines whether the disk is mounted
//  4. clemens_insert_disk returns the disk pointer for apps to
//     write to
//  5. clemens_eject_disk returns the disk pointer for apps to read from
//  6. there will be no memcpys in assign and eject since the pointers
//     to drive->disk are the ones used for reading and writing disks
//  7. clemens_assign_disk_buffer(mmio, drive_type, bits, bits_end)
//     called by application on init()
//  8. this means clem_storage_unit.cpp doesn't allocate any nibble buffers
//     this means clem_storage_unit constructor takes as input the hard disk
//     buffer, and so does unserialize()
//          - clem_storage_unit does not handle allocation of disk buffers anymore
bool clemens_assign_disk(ClemensMMIO *mmio, enum ClemensDriveType drive_type,
                         struct ClemensNibbleDisk *disk) {
    struct ClemensDrive *drive = clemens_drive_get(mmio, drive_type);
    if (!drive) {
        return false;
    }
    if (disk && drive->has_disk) {
        /* active disk found.; must unassign first */
        return false;
    }
    if (!disk) {
        return false;
    }
    /* filter out 'bad' disk/drive pairings before the IWM has a chance to flag
       them
    */
    if (drive_type == kClemensDrive_5_25_D1 || drive_type == kClemensDrive_5_25_D2) {
        if (disk->disk_type != CLEM_DISK_TYPE_5_25) {
            return false;
        }
    } else if (drive_type == kClemensDrive_3_5_D1 || drive_type == kClemensDrive_3_5_D2) {
        if (disk->disk_type != CLEM_DISK_TYPE_3_5) {
            return false;
        }
    } else {
        return false;
    }
    if (disk->disk_type != CLEM_DISK_TYPE_NONE) {
        CLEM_LOG("%s inserting disk", s_drive_names[drive_type]);
    }
    clem_iwm_insert_disk_old(&mmio->dev_iwm, drive, disk);
    return true;
}

void clemens_assign_disk_buffer(ClemensMMIO *mmio, enum ClemensDriveType drive_type,
                                uint8_t *bits_data, uint8_t *bits_data_end) {
    struct ClemensDrive *drive = clemens_drive_get(mmio, drive_type);
    if (!drive)
        return;
    if (drive_type == kClemensDrive_3_5_D1 || drive_type == kClemensDrive_3_5_D2) {
        drive->disk.disk_type = CLEM_DISK_TYPE_3_5;
    } else if (drive_type == kClemensDrive_5_25_D1 || drive_type == kClemensDrive_5_25_D2) {
        drive->disk.disk_type = CLEM_DISK_TYPE_5_25;
    } else {
        drive->disk.disk_type = CLEM_DISK_TYPE_NONE;
    }
    drive->disk.bits_data = bits_data;
    drive->disk.bits_data_end = bits_data_end;
}

struct ClemensNibbleDisk *clemens_insert_disk(ClemensMMIO *mmio, enum ClemensDriveType drive_type) {
    struct ClemensDrive *drive = clemens_drive_get(mmio, drive_type);
    struct ClemensNibbleDisk *disk = NULL;
    if (drive) {
        disk = clem_iwm_insert_disk(&mmio->dev_iwm, drive);
        if (disk) {
            CLEM_LOG("%s inserting disk", s_drive_names[drive_type]);
        }
    }
    return disk;
}

unsigned clemens_eject_disk_in_progress(ClemensMMIO *mmio, enum ClemensDriveType drive_type) {
    struct ClemensDrive *drive = clemens_drive_get(mmio, drive_type);
    if (!drive)
        return CLEM_EJECT_DISK_STATUS_NONE;

    return clem_iwm_eject_disk_in_progress(&mmio->dev_iwm, drive);
}

struct ClemensNibbleDisk *clemens_eject_disk(ClemensMMIO *mmio, enum ClemensDriveType drive_type) {
    struct ClemensDrive *drive = clemens_drive_get(mmio, drive_type);
    if (!drive)
        return NULL;
    return clem_iwm_eject_disk(&mmio->dev_iwm, drive);
}

bool clemens_assign_smartport_disk(ClemensMMIO *mmio, unsigned drive_index,
                                   struct ClemensSmartPortDevice *device) {
    if (drive_index >= CLEM_SMARTPORT_DRIVE_LIMIT)
        return false;
    if (mmio->active_drives.smartport[drive_index].device.device_id !=
        CLEM_SMARTPORT_DEVICE_ID_NONE)
        return false;
    memcpy(&mmio->active_drives.smartport[drive_index].device, device,
           sizeof(struct ClemensSmartPortDevice));
    return true;
}

void clemens_remove_smartport_disk(ClemensMMIO *mmio, unsigned drive_index,
                                   struct ClemensSmartPortDevice *device) {
    if (drive_index >= CLEM_SMARTPORT_DRIVE_LIMIT)
        return;

    if (mmio->active_drives.smartport[drive_index].device.device_id ==
        CLEM_SMARTPORT_DEVICE_ID_NONE)
        return;
    memcpy(device, &mmio->active_drives.smartport[drive_index].device,
           sizeof(struct ClemensSmartPortDevice));
    memset(&mmio->active_drives.smartport[drive_index].device, 0,
           sizeof(struct ClemensSmartPortDevice));
    mmio->active_drives.smartport[drive_index].unit_id = CLEM_SMARTPORT_DEVICE_ID_NONE;
}

bool clemens_is_drive_io_active(ClemensMMIO *mmio) {
    return clem_iwm_is_active(&mmio->dev_iwm, &mmio->active_drives);
}

ClemensMonitor *clemens_get_monitor(ClemensMonitor *monitor, ClemensMMIO *mmio) {
    struct ClemensVGC *vgc = &mmio->vgc;

    //  TODO: use vgc flags to detect NTSC vs PAL, Mono vs RGB
    monitor->signal = CLEM_MONITOR_SIGNAL_NTSC;
    monitor->signal = CLEM_MONITOR_COLOR_RGB;
    monitor->border_color = mmio->dev_rtc.ctl_c034 & 0x0f;
    monitor->text_color = ((vgc->text_bg_color & 0xf) << 4) | (vgc->text_fg_color & 0xf);

    if (vgc->mode_flags & CLEM_VGC_SUPER_HIRES) {
        monitor->width = 640;
        monitor->height = 400;
    } else {
        monitor->width = 560;
        monitor->height = 384;
    }

    return monitor;
}

ClemensVideo *clemens_get_text_video(ClemensVideo *video, ClemensMMIO *mmio) {
    struct ClemensVGC *vgc = &mmio->vgc;
    video->vbl_counter = vgc->vbl_counter;
    if (!(vgc->mode_flags & CLEM_VGC_GRAPHICS_MODE)) {
        video->scanline_start = 0;
    } else if (vgc->mode_flags & CLEM_VGC_MIXED_TEXT) {
        video->scanline_start = 20;
    } else {
        video->format = kClemensVideoFormat_None;
        return NULL;
    }
    video->scanline_count = CLEM_VGC_TEXT_SCANLINE_COUNT - video->scanline_start;
    video->scanline_limit = CLEM_VGC_TEXT_SCANLINE_COUNT;
    video->format = kClemensVideoFormat_Text;
    video->scanline_byte_cnt = 40;
    if ((mmio->mmap_register & CLEM_MEM_IO_MMAP_TXTPAGE2) &&
        !(mmio->mmap_register & CLEM_MEM_IO_MMAP_80COLSTORE)) {
        video->scanlines = vgc->text_2_scanlines;
    } else {
        video->scanlines = vgc->text_1_scanlines;
    }
    return video;
}

ClemensVideo *clemens_get_graphics_video(ClemensVideo *video, ClemensMachine *clem,
                                         ClemensMMIO *mmio) {
    struct ClemensVGC *vgc = &mmio->vgc;
    uint8_t *memory;
    int i;
    bool use_page_2 = (mmio->mmap_register & CLEM_MEM_IO_MMAP_TXTPAGE2) &&
                      !(mmio->mmap_register & CLEM_MEM_IO_MMAP_80COLSTORE);
    video->vbl_counter = vgc->vbl_counter;
    video->rgb_buffer_size = 0;
    video->rgb = NULL;
    video->has_640_mode_scanlines = false;
    if (vgc->mode_flags & CLEM_VGC_SUPER_HIRES) {
        video->format = kClemensVideoFormat_Super_Hires;
        video->scanline_count = CLEM_VGC_SHGR_SCANLINE_COUNT;
        video->scanline_byte_cnt = 160;
        video->scanline_limit = CLEM_VGC_SHGR_SCANLINE_COUNT;
        video->scanlines = vgc->shgr_scanlines;
        video->rgb = vgc->shgr_palettes;
        video->rgb_buffer_size = sizeof(vgc->shgr_palettes);
        memory = clem->mem.mega2_bank_map[1] + 0x9d00;
        for (i = 0; i < video->scanline_count; ++i) {
            unsigned control = memory[i];
            video->scanlines[i].control = control;
            video->has_640_mode_scanlines = video->has_640_mode_scanlines ||
                                            ((control & CLEM_VGC_SCANLINE_CONTROL_640_MODE) != 0);
        }
        return video;
    } else if (vgc->mode_flags & CLEM_VGC_GRAPHICS_MODE) {
        video->scanline_start = 0;
        if (vgc->mode_flags & CLEM_VGC_HIRES) {
            if ((vgc->mode_flags & CLEM_VGC_DBLRES_MASK) == CLEM_VGC_DBLRES_MASK) {
                video->format = kClemensVideoFormat_Double_Hires;
            } else {
                video->format = kClemensVideoFormat_Hires;
            }
            if (vgc->mode_flags & CLEM_VGC_MIXED_TEXT) {
                video->scanline_count = CLEM_VGC_HGR_SCANLINE_COUNT - 32;
            } else {
                video->scanline_count = CLEM_VGC_HGR_SCANLINE_COUNT;
            }
            video->scanline_limit = CLEM_VGC_HGR_SCANLINE_COUNT;
        } else {
            if ((vgc->mode_flags & CLEM_VGC_DBLRES_MASK) == CLEM_VGC_DBLRES_MASK) {
                video->format = kClemensVideoFormat_Double_Lores;
            } else {
                video->format = kClemensVideoFormat_Lores;
            }
            if (vgc->mode_flags & CLEM_VGC_MIXED_TEXT) {
                video->scanline_count = CLEM_VGC_TEXT_SCANLINE_COUNT - 4;
            } else {
                video->scanline_count = CLEM_VGC_TEXT_SCANLINE_COUNT;
            }
            video->scanline_limit = CLEM_VGC_TEXT_SCANLINE_COUNT;
        }
        video->scanline_byte_cnt = 40;
    } else {
        video->format = kClemensVideoFormat_None;
        return NULL;
    }
    if (vgc->mode_flags & CLEM_VGC_HIRES) {
        if (use_page_2) {
            video->scanlines = vgc->hgr_2_scanlines;
        } else {
            video->scanlines = vgc->hgr_1_scanlines;
        }
    } else {
        if (use_page_2) {
            video->scanlines = vgc->text_2_scanlines;
        } else {
            video->scanlines = vgc->text_1_scanlines;
        }
    }
    return video;
}

void clemens_monitor_to_video_coordinates(ClemensMonitor *monitor, ClemensVideo *video, int16_t *vx,
                                          int16_t *vy, int16_t mx, int16_t my) {
    switch (video->format) {
    case kClemensVideoFormat_Super_Hires:
        if (video->has_640_mode_scanlines) {
            *vx = mx;
        } else {
            *vx = mx / 2;
        }
        *vy = my / 2;
        break;
    case kClemensVideoFormat_Double_Hires:
        *vx = mx;
        *vy = my / 2;
        break;
    case kClemensVideoFormat_Hires:
        *vx = mx / 2;
        *vy = my / 2;
        break;
    case kClemensVideoFormat_Double_Lores:
        *vx = mx / 7;
        *vy = my / 8;
        break;
    case kClemensVideoFormat_Lores:
        *vx = mx / 14;
        *vy = my / 8;
        break;
    default:
        break;
    }
}

void clemens_assign_audio_mix_buffer(ClemensMMIO *mmio, struct ClemensAudioMixBuffer *mix_buffer) {
    memcpy(&mmio->dev_audio.mix_buffer, mix_buffer, sizeof(struct ClemensAudioMixBuffer));
    clem_sound_reset(&mmio->dev_audio);
}

ClemensAudio *clemens_get_audio(ClemensAudio *audio, ClemensMMIO *mmio) {
    struct ClemensDeviceAudio *device = &mmio->dev_audio;
    audio->data = device->mix_buffer.data;
    audio->frame_start = 0;
    audio->frame_count = device->mix_frame_index;
    audio->frame_stride = device->mix_buffer.stride;
    audio->frame_total = device->mix_buffer.frame_count;

    return audio;
}

void clemens_audio_next_frame(ClemensMMIO *mmio, unsigned consumed) {
    clem_sound_consume_frames(&mmio->dev_audio, consumed);
}

void clemens_input(ClemensMMIO *mmio, const struct ClemensInputEvent *input) {
    clem_adb_device_input(&mmio->dev_adb, input);
}

void clemens_input_key_toggle(ClemensMMIO *mmio, unsigned enabled) {
    clem_adb_device_key_toggle(&mmio->dev_adb, enabled);
}

unsigned clemens_get_adb_key_modifier_states(ClemensMMIO *mmio) {
    unsigned key_mod_state = mmio->dev_adb.keyb_reg[2];
    if (mmio->dev_adb.keyb.states[CLEM_ADB_KEY_ESCAPE]) {
        key_mod_state |= CLEM_ADB_KEY_MOD_STATE_ESCAPE;
    }
    return key_mod_state;
}

const uint8_t *clemens_get_ascii_from_a2code(unsigned input) {
    return clem_adb_ascii_from_a2code(input);
}

void clemens_rtc_set(ClemensMMIO *mmio, uint32_t seconds_since_1904) {
    clem_rtc_set_clock_time(&mmio->dev_rtc, seconds_since_1904);
}

const uint8_t *clemens_rtc_get_bram(ClemensMMIO *mmio, bool *is_dirty) {
    bool flag = clem_rtc_clear_bram_dirty(&mmio->dev_rtc);
    if (is_dirty) {
        *is_dirty = flag;
    }
    return mmio->dev_rtc.bram;
}

void clemens_rtc_set_bram_dirty(ClemensMMIO *mmio) { clem_rtc_set_bram_dirty(&mmio->dev_rtc); }

uint64_t clemens_clocks_per_second(ClemensMMIO *mmio, bool *is_slow_speed) {
    if (mmio->speed_c036 & CLEM_MMIO_SPEED_FAST_ENABLED) {
        *is_slow_speed = false;
    } else {
        *is_slow_speed = true;
    }
    return CLEM_CLOCKS_PHI0_CYCLE * CLEM_MEGA2_CYCLES_PER_SECOND;
}

// https://stackoverflow.com/questions/12855643/how-to-convert-a-string-from-utf8-to-latin1-in-c-c
// converts this character to an ISO latin 1 ASCII equivalent - encoding unrecognized values
// using percent-sign encoding
//
// items like \n are converted to \r unless preceeded by a \r
//
const char *clemens_clipboard_push_utf8_atom(ClemensMMIO *mmio, const char *utf8_str,
                                             const char *utf8_end) {
    //  suboptimal but only called once every fraction of a second while there's an active clipboard
    //  there are methods to make this branchless - investigate if performance becomes an issue.
    unsigned len = 0, utf8_code, shift;
    unsigned char ch;

    if (mmio->dev_adb.clipboard.tail > CLEM_ADB_CLIPBOARD_BUFFER_LIMIT / 2) {
        return utf8_str;
    }

    if (utf8_str != utf8_end) {
        //  Determine UTF8 atom to ingest
        ch = (unsigned char)(*utf8_str);
        len = ch < 0x80 ? 1 : !(ch & 0x20) ? 2 : !(ch & 0x10) ? 3 : !(ch * 0x08) ? 4 : len;
        if (utf8_str + len > utf8_end)
            len = 0; /* throw out non utf8 bytes */
    }
    if (len == 0)
        return utf8_end;
    if (len == 1) {
        //  skip \r as it will (usually) be succeeded by a \n (if not, then ???)
        if (ch != '\r') {
            if (ch == '\n')
                ch = '\r';
            clem_adb_clipboard_push_ascii_char(&mmio->dev_adb, ch);
        }
    } else {
        utf8_code = (unsigned char)(*utf8_str & (0xff >> (len + 1))) << ((len - 1) * 6);
        for (--len; len; --len)
            utf8_code |= ((unsigned char)(*(++utf8_str)) - 0x80) << ((len - 1) * 6);
        // percent encode the bytes
        shift = 32;
        while (shift) {
            shift -= 8;
            ch = ((utf8_code >> shift) & 0xff);
            if (ch) {
                clem_adb_clipboard_push_ascii_char(&mmio->dev_adb, '%');
                clem_adb_clipboard_push_ascii_char(&mmio->dev_adb, '0' + (ch >> 4));
                clem_adb_clipboard_push_ascii_char(&mmio->dev_adb, '0' + (ch & 0xf));
            }
        }
    }
    return utf8_str + len;
}

bool clemens_is_mmio_initialized(const ClemensMMIO *mmio) {
    return mmio->state_type == kClemensMMIOStateType_Active;
}

#if defined(HIRAV)
/* Hira-V: LAZY DEVICE SYNCS. Upstream syncs every device after every
   instruction. Most of those calls change nothing anyone sees until a point
   that can be known in advance: here each device is synced only when it is
   DUE -- at the first instruction end at or past that point -- and skipped
   calls are made up (one call over their whole span) when something looks.

   A device is due at once while what its sync does depends on being called
   each instruction; otherwise:
     VGC        the next scanline (its counters, IRQs, the SCB and palette reads)
     IWM        the drive off: never (its bit-cell clock is the same in one span)
     SCC        both channels off: never (a call sets the edges from the clock)
     sound      the next output sample, unless an oscillator interrupts
     gameport   no paddle timing: never
     ADB        the next 60 Hz poll, unless a command or an IRQ is pending
   Each of those spans is CHUNK-INVARIANT: one call over it leaves the device
   as the calls over its pieces would (sums of clocks, fixed-step loops), and
   is short where a sync's own arithmetic is 32-bit: a sample, a scanline, a
   60th of a second; never-due spans do not use the time they cover. (The
   paddles' timer would be chunk-invariant too -- every clock step is a
   multiple of 200, so 70 * dt / 200 never truncates -- but its 70U * dt
   overflows past 21 ms: synced every step while a timer runs.)

   Equivalent by construction, so no test can tell: the ADB's pending-IRQ
   check (only its own sync and I/O set irq_dispatch, and both clear or
   re-sync it).

   Before any I/O access (clem_mmio_read/write) every device is brought to the
   clock of the last clemens_emulate_mmio -- where upstream's are when the
   access is made -- and the instruction's own end syncs every device. The
   host does the same before it touches a device (clemens_input, a disk). */
#define HIRAV_NEVER UINT64_MAX
/* clem_vgc.c's and clem_adb.c's own */
#define HIRAV_VGC_SCAN_DURATION clem_calc_clocks_step_from_ns(CLEM_VGC_HORIZ_SCAN_TIME_NS)
#define HIRAV_ADB_STATE_CMD_DATA 1
enum { HIRAV_VGC, HIRAV_IWM, HIRAV_SCC, HIRAV_SOUND, HIRAV_GAMEPORT, HIRAV_ADB };
#define HIRAV_ALL    0x3fu
#define HIRAV_IO_ANY 0x80u

void clem_iwm_glu_sync_to(struct ClemensDeviceIWM *iwm, struct ClemensDriveBay *drives,
                          clem_clocks_time_t ts); /* clem_iwm.c */

static void _hirav_sync_device(ClemensMMIO *mmio, unsigned d, struct ClemensClock *clock) {
    struct ClemensDeviceMega2Memory m2mem;
    switch (d) {
    case HIRAV_VGC:
        clem_vgc_sync(&mmio->vgc, clock, mmio->e0_bank, mmio->e1_bank);
        break;
    case HIRAV_IWM:
        clem_iwm_glu_sync_to(&mmio->dev_iwm, &mmio->active_drives, clock->ts);
        break;
    case HIRAV_SCC:
        clem_scc_glu_sync(&mmio->dev_scc, clock);
        break;
    case HIRAV_SOUND:
        clem_sound_glu_sync(&mmio->dev_audio, clock);
        break;
    case HIRAV_GAMEPORT:
        clem_gameport_sync(&mmio->dev_adb.gameport, clock);
        break;
    case HIRAV_ADB:
        m2mem.e0_bank = mmio->e0_bank;
        m2mem.e1_bank = mmio->e1_bank;
        clem_adb_glu_sync(&mmio->dev_adb, &m2mem,
                          (uint32_t)(mmio->mega2_cycles - mmio->hirav_adb_m2));
        mmio->hirav_adb_m2 = mmio->mega2_cycles;
        break;
    }
    mmio->hirav_last_ts[d] = clock->ts;
}

/* When the device, just synced, is next due. */
static void _hirav_schedule(ClemensMMIO *mmio, unsigned d, clem_clocks_duration_t ref_step) {
    uint64_t due = 0;
    unsigned i;
    switch (d) {
    case HIRAV_VGC: {
        const struct ClemensVGC *vgc = &mmio->vgc;
        if (!(vgc->mode_flags & CLEM_VGC_INIT))
            due = vgc->ts_last_frame +
                  (HIRAV_VGC_SCAN_DURATION - vgc->dt_scanline);
        break;
    }
    case HIRAV_IWM: {
        /* drive on, too: its bit cells are the same in one span, and only I/O
           sees them (each IWM switch steps it to the access itself); but its
           hold timer turns the drive off -- and the CPU's speed back up -- at
           the first step end 70 * cells >= drive_hold_ns past (every clock a
           multiple of 200, so no step truncates). A SmartPort device: every
           step. */
        const struct ClemensDeviceIWM *iwm = &mmio->dev_iwm;
        due = HIRAV_NEVER;
        if (iwm->io_flags & CLEM_IWM_FLAG_DRIVE_ON) {
            if (iwm->drive_hold_ns > 0)
                due = iwm->timer_1sec_disabled
                          ? 0
                          : iwm->cur_clocks_ts + (uint64_t)CLEM_CLOCKS_14MHZ_CYCLE *
                                ((iwm->drive_hold_ns + CLEM_14MHZ_CYCLE_NS - 1) / CLEM_14MHZ_CYCLE_NS);
            for (i = 0; i < CLEM_SMARTPORT_DRIVE_LIMIT; ++i)
                if (mmio->active_drives.smartport[i].device.device_id != 0)
                    due = 0;
        }
        break;
    }
    case HIRAV_SCC:
        if (!(mmio->dev_scc.channel[0].regs[CLEM_SCC_WR3_RECV_CONTROL] & CLEM_SCC_RX_ENABLE) &&
            !(mmio->dev_scc.channel[0].regs[CLEM_SCC_WR5_XMIT_CONTROL] & CLEM_SCC_TX_ENABLE) &&
            !(mmio->dev_scc.channel[1].regs[CLEM_SCC_WR3_RECV_CONTROL] & CLEM_SCC_RX_ENABLE) &&
            !(mmio->dev_scc.channel[1].regs[CLEM_SCC_WR5_XMIT_CONTROL] & CLEM_SCC_TX_ENABLE))
            due = HIRAV_NEVER;
        break;
    case HIRAV_SOUND: {
        const struct ClemensDeviceAudio *glu = &mmio->dev_audio;
        const struct ClemensDeviceEnsoniq *doc = &glu->doc;
        const unsigned osc_cnt = (doc->reg[CLEM_ENSONIQ_REG_OSC_ENABLE] >> 1) + 1;
        for (i = 0; i < osc_cnt; ++i) {
            const uint8_t ctl = doc->reg[CLEM_ENSONIQ_REG_OSC_CTRL + i];
            if (!(ctl & CLEM_ENSONIQ_OSC_CTL_HALT) && (ctl & CLEM_ENSONIQ_OSC_CTL_IE))
                break;
        }
        if (i < osc_cnt)
            break;
        /* every oscillator halted (they mix nothing: 0 out) and the speaker
           idle (no click pending, its count stopped), no test tone: every
           sample is the same and makes no change -- they can be made in one
           go, when looked at (I/O, the host reading the frame's sound) */
        for (i = 0; i < osc_cnt; ++i)
            if (!(doc->reg[CLEM_ENSONIQ_REG_OSC_CTRL + i] & CLEM_ENSONIQ_OSC_CTL_HALT))
                break;
        if (i == osc_cnt && !glu->a2_speaker && glu->a2_speaker_frame_count < 0 &&
            !(glu->tone_frame_delta > 0)) {
            due = HIRAV_NEVER;
            break;
        }
        due = glu->dt_mix_sample > 0
                  ? glu->ts_last_frame + (glu->dt_mix_sample - glu->dt_mix_frame)
                  : HIRAV_NEVER;
        break;
    }
    case HIRAV_GAMEPORT:
        due = HIRAV_NEVER;
        for (i = 0; i < 4; ++i)
            if (mmio->dev_adb.gameport.paddle_timer_state[i] &&
                mmio->dev_adb.gameport.paddle_timer_ns[i])
                due = 0;
        break;
    case HIRAV_ADB:
        if (mmio->dev_adb.state != HIRAV_ADB_STATE_CMD_DATA && !mmio->dev_adb.irq_dispatch) {
            mmio->hirav_adb_m2_due =
                mmio->mega2_cycles + (CLEM_MEGA2_CYCLES_PER_60TH - mmio->dev_adb.poll_timer_us);
            return;
        }
        mmio->hirav_adb_m2_due = 0;
        return;
    }
    mmio->hirav_due_ts[d] = due;
}

/* The Mega II cycle count and the 60 Hz timer to the clock `now`: the clocks
   since the last update, plus the last remainder, divided in 32 bits (one
   call or many over a span: the same sum) -- unless the clock went back (a
   reset) or jumped 2^31: then whole. The delta in Mega II cycles. */
static uint32_t _hirav_m2_update(ClemensMMIO *mmio, uint64_t now) {
    const uint64_t since = now - mmio->hirav_phi0_clocks;
    uint32_t delta;
    if (!(since >> 31)) {
        const uint32_t sum = (uint32_t)since + mmio->hirav_phi0_rem;
        mmio->hirav_phi0_quot += sum / CLEM_CLOCKS_PHI0_CYCLE;
        mmio->hirav_phi0_rem = sum % CLEM_CLOCKS_PHI0_CYCLE;
    } else {
        mmio->hirav_phi0_quot = now / CLEM_CLOCKS_PHI0_CYCLE;
        mmio->hirav_phi0_rem = (uint32_t)(now % CLEM_CLOCKS_PHI0_CYCLE);
    }
    mmio->hirav_phi0_clocks = now;
    delta = (uint32_t)(mmio->hirav_phi0_quot - mmio->mega2_cycles);
    mmio->mega2_cycles += delta;
    mmio->timer_60hz_us += delta;
    return delta;
}

/* The devices in `mask` to the clock of the last clemens_emulate_mmio: where
   upstream has them while an instruction runs. Then they sync at its end. */
void hirav_mmio_catch_up(ClemensMMIO *mmio, unsigned mask) {
    struct ClemensClock clock;
    unsigned d;
    if (mmio->state_type != kClemensMMIOStateType_Active)
        return;
    clock.ts = mmio->hirav_sync_ts;
    clock.ref_step = CLEM_CLOCKS_PHI0_CYCLE;
    if (mask)
        _hirav_m2_update(mmio, clock.ts); /* the ADB counts Mega II cycles */
    for (d = 0; d <= HIRAV_ADB; ++d) {
        if ((mask >> d & 1) && mmio->hirav_last_ts[d] != clock.ts)
            _hirav_sync_device(mmio, d, &clock);
    }
    mmio->hirav_dirty |= mask | HIRAV_IO_ANY;
}

/* Which devices an I/O access at `addr` can reach, from the handlers
   clem_mmio_read/write call for it (clem_mmio.c); every one where it is not
   that plain. Card space reaches nothing with no card in the slots. */
unsigned hirav_mmio_io_mask(ClemensMMIO *mmio, uint16_t addr, uint8_t flags) {
    const unsigned r = addr & 0xff;
    unsigned i;
    if (flags & CLEM_OP_IO_CARD) {
        for (i = 0; i < CLEM_CARD_SLOT_COUNT; ++i)
            if (mmio->card_slot[i])
                return HIRAV_ALL;
        return 0;
    }
    if (r >= 0xe0 && r <= 0xef)
        return 1u << HIRAV_IWM;                         /* the IWM's switches */
    if (r == 0x31)
        return 1u << HIRAV_IWM;                         /* the disk interface */
    if (r <= 0x0f)                                      /* keyboard; memory map, 80 col */
        return 1u << HIRAV_ADB | 1u << HIRAV_VGC;
    if (r == 0x10 || (r >= 0x24 && r <= 0x27))
        return 1u << HIRAV_ADB;                         /* strobe; ADB GLU */
    if (r == 0x30)
        return 1u << HIRAV_SOUND | 1u << HIRAV_VGC;     /* speaker, floating bus */
    if (r >= 0x3c && r <= 0x3f)
        return 1u << HIRAV_SOUND;                       /* sound GLU */
    if (r >= 0x38 && r <= 0x3b)
        return 1u << HIRAV_SCC;
    if (r == 0x19 || r == 0x2e || r == 0x2f || (r >= 0x50 && r <= 0x57) ||
        (r >= 0x80 && r <= 0x8f))
        return 1u << HIRAV_VGC;                         /* counters, modes, floating bus */
    if ((r >= 0x58 && r <= 0x67) || r == 0x70)
        return 1u << HIRAV_ADB | 1u << HIRAV_GAMEPORT | 1u << HIRAV_VGC; /* AN, buttons, paddles */
    return HIRAV_ALL;
}
#endif

void clemens_emulate_mmio(ClemensMachine *clem, ClemensMMIO *mmio) {
    struct Clemens65C816 *cpu = &clem->cpu;
    struct ClemensClock clock;
    struct ClemensDeviceMega2Memory m2mem;
    uint32_t delta_mega2_cycles;
    uint32_t card_result;
    uint32_t card_irqs;
    uint32_t card_nmis;
    unsigned i, cyc;
    ClemensCard* card;
    uint8_t dma_bank, dma_data;
    uint16_t dma_addr;
    uint8_t dma_latch;

    if (!cpu->pins.resbIn) {
        //  don't actually process MMIO until reset cycle has completed (resbIn==true)
        mmio->state_type = kClemensMMIOStateType_Reset;
        return;
    }
    if (mmio->state_type == kClemensMMIOStateType_Reset) {
        clem_mmio_bind_machine(clem, mmio);
        clem_disk_reset_drives(&mmio->active_drives);
        clem_mmio_reset(mmio, &clem->tspec);
        /* extension cards reset handling */
        clem_iwm_speed_disk_gate(mmio, &clem->tspec);
        clock.ts = clem->tspec.clocks_spent;
        clock.ref_step = CLEM_CLOCKS_PHI0_CYCLE;
        for (i = 0; i < CLEM_CARD_SLOT_COUNT; ++i) {
            if (mmio->card_slot[i]) {
                mmio->card_slot[i]->io_reset(&clock, mmio->card_slot[i]->context);
            }
        }
        clem_iwm_speed_disk_gate(mmio, &clem->tspec);

        mmio->state_type = kClemensMMIOStateType_Active;
#if defined(HIRAV)
        mmio->hirav_dirty = HIRAV_ALL | HIRAV_IO_ANY; /* every device syncs at the next step */
        mmio->hirav_cards = false;
        for (i = 0; i < CLEM_CARD_SLOT_COUNT; ++i)
            if (mmio->card_slot[i])
                mmio->hirav_cards = true;
#endif
        return;
    }
    if (mmio->state_type != kClemensMMIOStateType_Active)
        return;

    //  record the last data access for switches that check if an I/O was accessed
    //  twice in succession
    if (clem->cpu.pins.vdaOut) {
        mmio->last_data_address = (((uint32_t)clem->cpu.pins.bank) << 16) | clem->cpu.pins.adr;
    }

#if defined(HIRAV)
    /* Hira-V: the common step -- no I/O, no card, and the clock short of the
       next event (a device due, the ADB's poll, the 60 Hz tick). Then nothing
       below changes anything but the Mega II count and the 60 Hz timer, which
       are sums brought up to date when next looked at; no device syncs, the
       gate is not called, and the IRQ and NMI lines are made of fields only
       a sync, a tick or I/O change, so they (and the pins) are as the last
       step left them. Only the CPU's IRQ/NMI entry, which its flags decide. */
    if (!mmio->hirav_dirty && !mmio->hirav_cards &&
        clem->tspec.clocks_spent < mmio->hirav_next_event) {
        mmio->hirav_sync_ts = clem->tspec.clocks_spent;
        if (!cpu->pins.irqbIn && cpu->state_type == kClemensCPUStateType_Execute &&
            !(cpu->regs.P & kClemensCPUStatus_IRQDisable))
            cpu->state_type = kClemensCPUStateType_IRQ;
        if (!cpu->pins.nmibIn)
            cpu->state_type = kClemensCPUStateType_NMI;
        return;
    }
#endif

#if defined(HIRAV)
    /* Hira-V: the gate is a function of the speed register, the IWM's drive
       flags and the steps, which only I/O changes -- or the IWM's own sync
       (its drive-off timer); otherwise it would set what it set last time */
    const bool hirav_io = mmio->hirav_dirty != 0;
    bool hirav_iwm_synced = false;
    if (hirav_io)
#endif
    clem_iwm_speed_disk_gate(mmio, &clem->tspec);

    //  1 mega2 cycle = 1023 nanoseconds
    //  1 fast cycle = 1023 / (2864/1023) nanoseconds

    //  1 fast cycle = 1 mega2 cycle (ns) / (clocks_step_mega2 / clocks_step) =
    //      (1 mega2 cycle (ns) * clocks_step) / clocks_step_mega2

    //  TODO: this mega2_cycles thing is not really used (really old code)... remove it.
    //        deal with 60hz timer differently.
#if defined(HIRAV)
    delta_mega2_cycles = _hirav_m2_update(mmio, clem->tspec.clocks_spent);
#else
    delta_mega2_cycles =
        (uint32_t)((clem->tspec.clocks_spent / CLEM_CLOCKS_PHI0_CYCLE) - mmio->mega2_cycles);
    mmio->mega2_cycles += delta_mega2_cycles;
    mmio->timer_60hz_us += delta_mega2_cycles;
#endif


    m2mem.e0_bank = mmio->e0_bank;
    m2mem.e1_bank = mmio->e1_bank;

    clock.ts = clem->tspec.clocks_spent;
    clock.ref_step = CLEM_CLOCKS_PHI0_CYCLE;

    card_nmis = 0;
    card_irqs = 0;
    for (i = 0; i < CLEM_CARD_SLOT_COUNT; ++i) {
        card = mmio->card_slot[i];
        if (!card)
            continue;
        card_result = (*card->io_sync)(&clock, card->context);
        if (card_result & CLEM_CARD_IRQ)
            card_irqs |= (CLEM_IRQ_SLOT_1 << i);
        if (card_result & CLEM_CARD_NMI)
            card_nmis |= (1 << i);
        if (card_result & CLEM_CARD_DMA) {
            //  run one dma per mega2 cycle - perhaps this is overkill given
            //  our use-case
            for (cyc = 0; cyc < delta_mega2_cycles; ++cyc) {
                //  address bus half-cycle
                dma_latch = (*card->io_dma)(&dma_bank, &dma_addr, true, card->context);
                if (!dma_latch) {
                    //  read data half-cycle
                    clem_read(clem, &dma_data, dma_addr, dma_bank, 0);
                }
                //  data half-cycle
                dma_latch = (*card->io_dma)(&dma_data, &dma_addr, false, card->context);
                if (dma_latch) {
                    //  write data half-cycle
                    clem_write(clem, dma_data, dma_addr, dma_bank, 0);     
                }
            }
        }
    }

#if defined(HIRAV)
    /* Hira-V: each device when it is due (above); all of them after an I/O
       access. In upstream's order. */
    mmio->hirav_sync_ts = clock.ts;
    if (mmio->hirav_dirty || clock.ts >= mmio->hirav_next_due ||
        mmio->mega2_cycles >= mmio->hirav_adb_m2_due) {
        uint64_t next = HIRAV_NEVER;
        for (i = 0; i <= HIRAV_ADB; ++i) {
            const bool due = i == HIRAV_ADB ? mmio->mega2_cycles >= mmio->hirav_adb_m2_due
                                            : clock.ts >= mmio->hirav_due_ts[i];
            if ((mmio->hirav_dirty >> i & 1) || due) {
                _hirav_sync_device(mmio, i, &clock);
                _hirav_schedule(mmio, i, clock.ref_step);
                if (i == HIRAV_IWM)
                    hirav_iwm_synced = true;
            }
            if (i != HIRAV_ADB && mmio->hirav_due_ts[i] < next)
                next = mmio->hirav_due_ts[i];
        }
        mmio->hirav_next_due = next;
    }
    mmio->hirav_dirty = 0;
    (void)m2mem;
#else
    clem_vgc_sync(&mmio->vgc, &clock, clem->mem.mega2_bank_map[0], clem->mem.mega2_bank_map[1]);
    clem_iwm_glu_sync(&mmio->dev_iwm, &mmio->active_drives, &clem->tspec);
    clem_scc_glu_sync(&mmio->dev_scc, &clock);
    clem_sound_glu_sync(&mmio->dev_audio, &clock);
    clem_gameport_sync(&mmio->dev_adb.gameport, &clock);

    /* background execution of some async devices on the 60 hz timer */
    /* TODO: ADB autopoll should occur on the VBL, also mega2 cycles aren't 1us (close!)
       ADB should use clocks like all other subsystems (ADB was the second subsystem written
       for this emulator!) */
    clem_adb_glu_sync(&mmio->dev_adb, &m2mem, delta_mega2_cycles);
#endif

    while (mmio->timer_60hz_us >= CLEM_MEGA2_CYCLES_PER_60TH) {
        clem_timer_sync(&mmio->dev_timer, CLEM_MEGA2_CYCLES_PER_60TH);
        if (clem->resb_counter <= 0 && mmio->dev_adb.keyb.reset_key) {
            /* TODO: move into its own utility */
            clem->resb_counter = 2;
            clem->cpu.pins.resbIn = false;
        }
        mmio->timer_60hz_us -= CLEM_MEGA2_CYCLES_PER_60TH;
    }

#if defined(HIRAV)
    {
        /* the next event as a clock: the soonest device due; the Mega II
           count reaching the ADB's poll, and the 60 Hz tick (count Q is
           reached at clock Q * CLEM_CLOCKS_PHI0_CYCLE) */
        uint64_t next = mmio->hirav_next_due;
        const uint64_t adb_q = mmio->hirav_adb_m2_due > mmio->mega2_cycles
                                   ? mmio->hirav_phi0_quot + (mmio->hirav_adb_m2_due - mmio->mega2_cycles)
                                   : 0;
        const uint64_t tick_q =
            mmio->hirav_phi0_quot + (CLEM_MEGA2_CYCLES_PER_60TH - mmio->timer_60hz_us);
        if (adb_q * CLEM_CLOCKS_PHI0_CYCLE < next)
            next = adb_q * CLEM_CLOCKS_PHI0_CYCLE;
        if (tick_q * CLEM_CLOCKS_PHI0_CYCLE < next)
            next = tick_q * CLEM_CLOCKS_PHI0_CYCLE;
        mmio->hirav_next_event = next;
    }
#endif
    mmio->irq_line = (mmio->dev_adb.irq_line | mmio->dev_timer.irq_line | mmio->dev_audio.irq_line |
                      mmio->vgc.irq_line | mmio->dev_scc.irq_line | card_irqs);
    mmio->nmi_line = card_nmis;
#if defined(HIRAV)
    if (hirav_io || hirav_iwm_synced)
#endif
    clem_iwm_speed_disk_gate(mmio, &clem->tspec);

    cpu->pins.irqbIn = mmio->irq_line == 0;
    cpu->pins.nmibIn = mmio->nmi_line == 0;

    /* IRQB low triggers an interrupt next frame */
    if (!cpu->pins.irqbIn && cpu->state_type == kClemensCPUStateType_Execute) {
        if (!(cpu->regs.P & kClemensCPUStatus_IRQDisable)) {
            cpu->state_type = kClemensCPUStateType_IRQ;
        }
    }
    /* NMIB overrides IRQB settings and ignores IRQ disable */
    if (!cpu->pins.nmibIn) {
        cpu->state_type = kClemensCPUStateType_NMI;
    }
}
