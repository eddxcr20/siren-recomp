#include "ps2_runtime.h"
#include "ps2_hle.h"
#include <string.h>

enum {
    PAD_STATE_DISCONN = 0,
    PAD_STATE_STABLE  = 6
};

enum {
    PAD_REQ_COMPLETE = 0
};

enum {
    PAD_INFO_CUR_ID     = 1,
    PAD_INFO_CUR_EXID   = 2,
    PAD_INFO_CUR_EXOFFS = 3,
    PAD_INFO_ID_TABLE   = 4
};

enum {
    PAD_ID_DIGITAL = 4,
    PAD_ID_ANALOG  = 7
};

enum {
    PAD_BTN_UP = 4, PAD_BTN_RIGHT = 5, PAD_BTN_DOWN = 6, PAD_BTN_LEFT = 7,
    PAD_BTN_L2 = 8, PAD_BTN_R2 = 9, PAD_BTN_L1 = 10, PAD_BTN_R1 = 11,
    PAD_BTN_TRIANGLE = 12, PAD_BTN_CIRCLE = 13, PAD_BTN_CROSS = 14,
    PAD_BTN_SQUARE = 15
};

#define PAD_READ_SIZE      32
#define PAD_MODES          2
#define PAD_ACTUATORS      2

static const u8 pad_id_table[PAD_MODES] = { PAD_ID_DIGITAL, PAD_ID_ANALOG };

typedef struct {
    int open;
    int mode;
    int pressure;
} libpad_port;

static libpad_port ports[PS2_PAD_PORTS];

void ps2_libpad_reset(void) {
    memset(ports, 0, sizeof(ports));
}

static libpad_port *port_at(ps2_ctx *ctx) {
    int port = (int)ps2_arg(ctx, 0);
    int slot = (int)ps2_arg(ctx, 1);
    if (port < 0 || port >= PS2_PAD_PORTS || slot != 0) return NULL;
    return &ports[port];
}

static libpad_port *stable_port(ps2_ctx *ctx) {
    libpad_port *p = port_at(ctx);
    if (!p || !p->open) return NULL;
    if (!ps2_pad_host[p - ports].connected) return NULL;
    return p;
}

void hle_scePadInit(ps2_ctx *ctx) {
    ps2_libpad_reset();
    HRET(1);
}

void hle_scePadSetWarningLevel(ps2_ctx *ctx) {
    HRET(1);
}

void hle_scePadPortOpen(ps2_ctx *ctx) {
    libpad_port *p = port_at(ctx);
    if (!p) { HRET(0); return; }
    memset(p, 0, sizeof(*p));
    p->open = 1;
    HRET(1);
}

void hle_scePadGetState(ps2_ctx *ctx) {
    HRET(stable_port(ctx) ? PAD_STATE_STABLE : PAD_STATE_DISCONN);
}

void hle_scePadGetReqState(ps2_ctx *ctx) {
    HRET(PAD_REQ_COMPLETE);
}

void hle_scePadInfoMode(ps2_ctx *ctx) {
    libpad_port *p = stable_port(ctx);
    int term = (int)ps2_arg(ctx, 2);
    int offs = (int)ps2_arg(ctx, 3);
    if (!p) { HRET(0); return; }
    switch (term) {
    case PAD_INFO_CUR_ID:
    case PAD_INFO_CUR_EXID:
        HRET(pad_id_table[p->mode]);
        return;
    case PAD_INFO_CUR_EXOFFS:
        HRET(p->mode);
        return;
    case PAD_INFO_ID_TABLE:
        if (offs == -1) { HRET(PAD_MODES); return; }
        HRET(offs >= 0 && offs < PAD_MODES ? pad_id_table[offs] : 0);
        return;
    }
    HRET(0);
}

void hle_scePadSetMainMode(ps2_ctx *ctx) {
    libpad_port *p = stable_port(ctx);
    int offs = (int)ps2_arg(ctx, 2);
    if (!p || offs < 0 || offs >= PAD_MODES) { HRET(0); return; }
    p->mode = offs;
    p->pressure = 0;
    HRET(1);
}

void hle_scePadInfoAct(ps2_ctx *ctx) {
    libpad_port *p = stable_port(ctx);
    int actno = (int)ps2_arg(ctx, 2);
    if (!p) { HRET(0); return; }
    HRET(actno == -1 ? PAD_ACTUATORS : 0);
}

void hle_scePadSetActAlign(ps2_ctx *ctx) {
    HRET(stable_port(ctx) && ps2_arg(ctx, 2) ? 1 : 0);
}

void hle_scePadSetActDirect(ps2_ctx *ctx) {
    HRET(stable_port(ctx) && ps2_arg(ctx, 2) ? 1 : 0);
}

void hle_scePadInfoPressMode(ps2_ctx *ctx) {
    HRET(stable_port(ctx) ? 1 : 0);
}

void hle_scePadEnterPressMode(ps2_ctx *ctx) {
    libpad_port *p = stable_port(ctx);
    if (!p || p->mode != 1) { HRET(0); return; }
    p->pressure = 1;
    HRET(1);
}

static u8 pressure(u16 buttons, int bit) {
    return (buttons >> bit) & 1 ? 0xFF : 0;
}

static u8 trigger(u16 buttons, u16 host_buttons, int bit, u8 host_level) {
    if (!((buttons >> bit) & 1)) return 0;
    return (host_buttons >> bit) & 1 && host_level ? host_level : 0xFF;
}

void hle_scePadRead(ps2_ctx *ctx) {
    libpad_port *p = stable_port(ctx);
    u32 buf = ps2_arg(ctx, 2);
    const ps2_pad_state *st;
    u8 d[PAD_READ_SIZE];
    u16 buttons;
    int size;
    if (!p || !buf) { HRET(0); return; }
    st = &ps2_pad_host[p - ports];
    buttons = ps2_pad_read_buttons((int)(p - ports));
    memset(d, 0, sizeof(d));
    d[1] = p->mode == 0 ? 0x41 : p->pressure ? 0x79 : 0x73;
    d[2] = (u8)~buttons;
    d[3] = (u8)(~buttons >> 8);
    if (p->mode == 1) {
        d[4] = st->rx;
        d[5] = st->ry;
        d[6] = st->lx;
        d[7] = st->ly;
    }
    if (p->pressure) {
        d[8]  = pressure(buttons, PAD_BTN_RIGHT);
        d[9]  = pressure(buttons, PAD_BTN_LEFT);
        d[10] = pressure(buttons, PAD_BTN_UP);
        d[11] = pressure(buttons, PAD_BTN_DOWN);
        d[12] = pressure(buttons, PAD_BTN_TRIANGLE);
        d[13] = pressure(buttons, PAD_BTN_CIRCLE);
        d[14] = pressure(buttons, PAD_BTN_CROSS);
        d[15] = pressure(buttons, PAD_BTN_SQUARE);
        d[16] = pressure(buttons, PAD_BTN_L1);
        d[17] = pressure(buttons, PAD_BTN_R1);
        d[18] = trigger(buttons, st->buttons, PAD_BTN_L2, st->l2);
        d[19] = trigger(buttons, st->buttons, PAD_BTN_R2, st->r2);
    }
    size = 2 + 2 * (d[1] & 0x0F);
    ps2_put_mem(buf, d, sizeof(d));
    HRET(size);
}
