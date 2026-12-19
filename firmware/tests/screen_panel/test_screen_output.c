/* 正式输出分支：测量经面板快照和DGUS编码到达屏幕，硬件边界用固定快照替代。 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src/app/screen_panel.c"

const struct device mock_gpio = {0};
static int64_t clock_ms = 1000;
static struct output_snapshot measured;
static unsigned int starts, stops;
static bool supply_contacts;
#if defined(CONFIG_HT_DRS)
static struct drs_snapshot supply;
void drs_io_snapshot(struct drs_snapshot *value) { *value=supply; }
#endif
static unsigned int clear_requests;
int output_clear(void) { ++clear_requests; return 0; }
static uint8_t requested_range;
static uint32_t requested_current;
#if defined(CONFIG_HT_OUTPUT_BENCH)
static unsigned int debug_starts;
static uint8_t debug_relay;
static bool debug_wave;
static uint32_t debug_frequency;
static uint16_t debug_mvpp;
int output_debug(uint8_t relay, uint32_t frequency, uint16_t mvpp, bool wave)
{ debug_frequency=frequency; debug_mvpp=mvpp; ++debug_starts; debug_relay=relay; debug_wave=wave; return 0; }
#endif
static char current[VIEW_TEXT_BYTES], voltage[VIEW_TEXT_BYTES];
static char wave_text[VIEW_TEXT_BYTES], relay_text[VIEW_TEXT_BYTES];

int64_t k_uptime_get(void) { return clock_ms; }
void k_msleep(int ms) { clock_ms += ms; }
unsigned int irq_lock(void) { return 0; }
void irq_unlock(unsigned int key) { (void)key; }
bool gpio_is_ready_dt(const struct gpio_dt_spec *pin) { (void)pin; return true; }
int gpio_port_get_raw(const struct device *port, gpio_port_value_t *value)
{ (void)port; *value = BIT(6) | BIT(7); return 0; }
int gpio_pin_configure_dt(const struct gpio_dt_spec *pin, int flags)
{ (void)pin; (void)flags; return 0; }
int gpio_pin_interrupt_configure_dt(const struct gpio_dt_spec *pin, int flags)
{ (void)pin; (void)flags; return 0; }
void gpio_init_callback(struct gpio_callback *cb,
    void (*fn)(const struct device *, struct gpio_callback *, gpio_port_pins_t), uint32_t mask)
{ (void)cb; (void)fn; (void)mask; }
int gpio_add_callback(const struct device *port, struct gpio_callback *cb)
{ (void)port; (void)cb; return 0; }
int gpio_remove_callback(const struct device *port, struct gpio_callback *cb)
{ (void)port; (void)cb; return 0; }
int board_io_read(uint32_t *value) { *value = BIT(BOARD_BAT); return 0; }
bool board_io_has_supply_contacts(void) { return supply_contacts; }
int relay_io_check(void) { return 0; }
int relay_io_read_panel(uint8_t *value) { *value = 0x3f; return 0; }
int screen_uart_init(enum screen_uart_port port) { (void)port; return 0; }
int screen_uart_check(enum screen_uart_port port) { (void)port; return 0; }
int screen_uart_read(enum screen_uart_port port, uint8_t *data, size_t capacity)
{ (void)port; (void)data; (void)capacity; return 0; }
int screen_uart_write(enum screen_uart_port port, const uint8_t *data, size_t length)
{ (void)port; (void)data; (void)length; return 0; }
void screen_uart_stop(enum screen_uart_port port) { (void)port; }
int output_init(void) { return 0; }
void output_inputs(uint8_t raw, bool connected, bool io_ok)
{ (void)raw; (void)connected; (void)io_ok; }
int output_start(uint8_t range, uint32_t frequency, uint32_t target_mva)
{ requested_range=range; (void)frequency; (void)target_mva; ++starts; return 0; }
int output_start_current(uint8_t range, uint32_t frequency, uint32_t target_ma)
{ requested_range=range; requested_current=target_ma; (void)frequency; ++starts; return 0; }
void output_stop(void) { ++stops; }
void output_snapshot(struct output_snapshot *value) { *value = measured; }
void output_shutdown(void) { }

static int capture(void *ctx, const uint8_t *data, size_t length)
{
    struct dgus_frame frame;
    (void)ctx;
    assert(dgus_decode(DGUS_CRC_NONE, data, length, &frame) == 0);
    char *text = frame.vp == 0x1100 ? current : frame.vp == 0x1110 ? voltage :
        frame.vp == 0x1330 ? wave_text : frame.vp == 0x1300 ? relay_text : NULL;
    if (text) {
        assert(frame.count == VIEW_TEXT_BYTES / 2);
        for (size_t i = 0; i < frame.count; ++i) {
            text[i * 2] = (char)(frame.words[i] >> 8);
            text[i * 2 + 1] = (char)frame.words[i];
        }
    }
    return 0;
}

static struct service setup(void)
{
    struct service s = {.link.connected = true, .digital_valid = true, .digital = BIT(BOARD_BAT)};
    const struct panel_config limits = {7070, 50000};
    assert(panel_init(&s.panel, &limits, PANEL_VA, true, false) == 0);
    event_log_init(&s.log);
    measured = (struct output_snapshot){
        .ready = true, .range = 3, .frequency = 8000, .elapsed_seconds = 37,
        .signal.reading = {.voltage_mv = 12340, .current_ma = 1250, .time_ms = 990, .valid = true}
    };
    return s;
}

static struct view_snapshot render(struct service *s, const char *amps, const char *volts)
{
    struct view_snapshot value;
    snapshot(s, &value);
    memset(current, 0xff, sizeof(current));
    memset(voltage, 0xff, sizeof(voltage));
    assert(view_refresh(&s->view, &value, DGUS_CRC_NONE, capture, NULL) == VIEW_OK);
    assert(strcmp(current, amps) == 0 && strcmp(voltage, volts) == 0);
    assert(starts == 0);
    return value;
}

static void standby(void)
{
    struct service s = setup();
    struct view_snapshot value = render(&s, "1.250", "12.340");
    assert(value.state == VIEW_STANDBY && value.output == VIEW_OUTPUT_UNAVAILABLE);
    assert(value.values[VIEW_CURRENT].valid && value.values[VIEW_VOLTAGE].valid);
    assert(!value.values[VIEW_RANGE].valid && !value.values[VIEW_FREQUENCY].valid);
    assert(!value.values[VIEW_ELAPSED].valid);
    measured.signal.reading.current_ma = 0;
    measured.signal.reading.voltage_mv = 0;
    (void)render(&s, "0.000", "0.000");
}

static void battery_source(void)
{
    for(int legacy=0;legacy<=1;++legacy) {
        supply_contacts=legacy;
        struct service s=setup();s.digital_valid=false;
        update_digital(&s,0);
        struct view_snapshot v=render(&s,"1.250","12.340");
        assert(v.battery==(legacy?VIEW_POWER_ALARM:VIEW_POWER_UNKNOWN));
        assert(s.log.count==(size_t)legacy);
        update_digital(&s,BIT(BOARD_BAT));
        v=render(&s,"1.250","12.340");
        assert(v.battery==(legacy?VIEW_POWER_NORMAL:VIEW_POWER_UNKNOWN));
        assert(s.log.count==(size_t)(legacy*2));
        update_digital(&s,BIT(BOARD_OC)|BIT(BOARD_BAT));
        assert(s.log.count==(size_t)(legacy*2+1));
    }
}
#if defined(CONFIG_HT_DRS)
static void drs_display(void)
{
    struct service s=setup();
    update_digital(&s,0);
    assert(event_log_count(&s.log)==0);
    supply=(struct drs_snapshot){.valid=true,.time_ms=clock_ms,.system=32};
    update_digital(&s,0);
    struct view_snapshot v=render(&s,"1.250","12.340");
    assert(v.battery==VIEW_POWER_NORMAL && v.log_count==1 && v.logs[0].kind==EVENT_BATTERY_OK);
    supply.charge=1u<<11;
    update_digital(&s,0);
    update_digital(&s,0);
    v=render(&s,"1.250","12.340");
    assert(v.battery==VIEW_POWER_ALARM && v.log_count==2 && v.logs[0].kind==EVENT_BATTERY_ALARM);
    supply.valid=false;
    update_digital(&s,0);
    assert(render(&s,"1.250","12.340").battery==VIEW_POWER_UNKNOWN);
    supply.valid=true;supply.charge=0;supply.time_ms=clock_ms-2000;
    update_digital(&s,0);
    assert(render(&s,"1.250","12.340").battery==VIEW_POWER_UNKNOWN);
    assert(event_log_count(&s.log)==2);
    supply.time_ms=clock_ms;
    update_digital(&s,0);
    v=render(&s,"1.250","12.340");
    assert(v.battery==VIEW_POWER_NORMAL && v.log_count==3 && v.logs[0].kind==EVENT_BATTERY_OK);
    assert(!starts);
}
#endif

static void measurement_age(void)
{
    struct service s = setup();
    (void)render(&s, "1.250", "12.340");
    measured.signal.reading.valid = false;
    (void)render(&s, "--", "--");
    measured.signal.reading.valid = true;
    measured.signal.reading.time_ms = clock_ms - 149;
    (void)render(&s, "1.250", "12.340");
    ++clock_ms;
    struct view_snapshot value = render(&s, "--", "--");
    assert(!value.values[VIEW_CURRENT].valid && !value.values[VIEW_VOLTAGE].valid);
    measured.signal.reading.time_ms = clock_ms + 1;
    (void)render(&s, "--", "--");
    measured.signal.reading.time_ms = clock_ms;
    (void)render(&s, "1.250", "12.340");
}

static void output_states(void)
{
    struct service s = setup();
    measured.active = measured.switching = measured.matching = true;
    struct view_snapshot value = render(&s, "1.250", "12.340");
    assert(value.state == VIEW_SWITCHING && value.output == VIEW_OUTPUT_RUNNING);
    assert(value.values[VIEW_RANGE].valid && value.values[VIEW_RANGE].value == 30);
    assert(value.values[VIEW_FREQUENCY].valid && value.values[VIEW_FREQUENCY].value == 8000);
    assert(!value.values[VIEW_ELAPSED].valid);
    measured.switching = measured.matching = false;
    measured.running = true;
    value = render(&s, "1.250", "12.340");
    assert(value.state == VIEW_RUNNING);
    assert(value.values[VIEW_ELAPSED].valid && value.values[VIEW_ELAPSED].value == 37);
    measured.active = measured.running = false;
    value = render(&s, "1.250", "12.340");
    assert(value.state == VIEW_STANDBY && !value.values[VIEW_ELAPSED].valid);
    assert(!value.values[VIEW_RANGE].valid && !value.values[VIEW_FREQUENCY].valid);
    measured.fault = true;
    (void)render(&s, "--", "--");
}


static void press_mask(struct service *s, uint8_t mask)
{
    assert(update_keys(s,0x3f,clock_ms)==0); clock_ms+=30;
    assert(update_keys(s,0x3f,clock_ms)==0); clock_ms+=30;
    uint8_t raw=(uint8_t)(0x3f & ~mask);
    assert(update_keys(s,raw,clock_ms)==0); clock_ms+=30;
    assert(update_keys(s,raw,clock_ms)==0); clock_ms+=30;
}

static void press(struct service *s, enum panel_key key) { press_mask(s, BIT(key)); }

static void simultaneous_stop(void)
{
    struct service s=setup();
    measured.available=measured.active=measured.running=true;
    s.panel.apparent_mva=1000;update_output(&s,true);
    press(&s,PANEL_KEY_RIGHT);
    for(int i=0;i<4;++i)press(&s,PANEL_KEY_DOWN);
    assert(s.panel.field==PANEL_OUTPUT && s.panel.output_running);
    press_mask(&s,BIT(PANEL_KEY_LEFT)|BIT(PANEL_KEY_OK));
    assert(stops==1 && starts==0 && s.panel.page==PANEL_PAGE_SETTINGS);
    press_mask(&s,BIT(PANEL_KEY_RIGHT)|BIT(PANEL_KEY_ENCODER));
    assert(stops==2 && starts==0 && s.panel.page==PANEL_PAGE_SETTINGS);
}

static void idle_protection(void)
{
    struct service s=setup();
    update_digital(&s,BIT(BOARD_OC));
    struct view_snapshot v=render(&s,"--","--");
    assert(v.state==VIEW_FAULT && v.output==VIEW_OUTPUT_FAULT && v.reason==OUTPUT_REASON_OC);
    update_digital(&s,0);
    measured.clear_needed=true;
    measured.blocked=OUTPUT_REASON_BIT(OUTPUT_REASON_OV);
    v=render(&s,"--","--");
    assert(v.state==VIEW_FAULT && v.output==VIEW_OUTPUT_FAULT && v.reason==OUTPUT_REASON_OV);
    measured.clear_needed=false;measured.blocked=0;
    v=render(&s,"1.250","12.340");
    assert(v.state==VIEW_STANDBY && v.reason==OUTPUT_REASON_NONE);
}
#if defined(CONFIG_HT_OUTPUT_BENCH)
static void debug_keys(void)
{
    struct service s=setup(); s.panel.debug_enabled=true;
    press(&s,PANEL_KEY_LEFT); assert(s.panel.page==PANEL_PAGE_DAC && stops==1);
    press(&s,PANEL_KEY_LEFT); assert(s.panel.page==PANEL_PAGE_DEBUG && stops==2);
    assert(panel_rotate(&s.panel,2)==0); press(&s,PANEL_KEY_ENCODER);
    assert(debug_starts==1 && debug_relay==2 && !debug_wave && starts==0);
    for(unsigned i=0;i<3;++i) press(&s,PANEL_KEY_DOWN);
    assert(panel_rotate(&s.panel,1)==0); press(&s,PANEL_KEY_OK);
    assert(debug_starts==2 && debug_wave);
    measured.debug.trial=true; measured.debug.busy=true;
    update_output(&s,true); assert(s.panel.debug.wave);
    measured.debug.wave=true; measured.debug.coils=2;
    measured.debug.seconds=9; measured.available=true; update_output(&s,true);
    struct view_snapshot v; snapshot(&s,&v);
    assert(v.debug.state==2 && v.debug.coils==2 && v.debug.seconds==9);
    press(&s,PANEL_KEY_OK); assert(stops==3 && debug_starts==2);
    press(&s,PANEL_KEY_RIGHT); assert(stops==4 && s.panel.page==PANEL_PAGE_DAC);
    assert(s.panel.debug.choice[0]==0);
}
static void dac_keys(void)
{
    struct service s=setup(); s.panel.debug_enabled=true;
    press(&s,PANEL_KEY_LEFT);
    assert(s.panel.page==PANEL_PAGE_DAC && stops==1);
    measured.available=false; measured.debug.dac_available=true;
    struct view_snapshot v; snapshot(&s,&v);
    assert(v.debug.state==0 && v.debug.relay==0 && v.debug.field==1);
    assert(v.debug.frequency==2000 && v.debug.millivolts_pp==10);
    s.panel.page=PANEL_PAGE_DEBUG;
    snapshot(&s,&v); assert(v.debug.state==0);
    s.panel.debug.choice[0]=8;
    snapshot(&s,&v); assert(v.debug.state==3);
    s.panel.page=PANEL_PAGE_DAC;
    for (unsigned i=0;i<2;++i) press(&s,PANEL_KEY_DOWN);
    assert(panel_rotate(&s.panel,1)==0); press(&s,PANEL_KEY_ENCODER);
    assert(debug_starts==1 && debug_wave && debug_relay==0);
    assert(debug_frequency==2000 && debug_mvpp==10 && starts==0);
    measured.debug.trial=measured.debug.busy=measured.debug.wave=true;
    measured.debug.seconds=8; update_output(&s,true); snapshot(&s,&v);
    assert(v.debug.state==2 && v.debug.seconds==8 && v.debug.relay==0);
    press(&s,PANEL_KEY_OK); assert(stops==2 && debug_starts==1);
    measured.debug.dac_available=false; snapshot(&s,&v); assert(v.debug.state==2);
    measured.debug.wave=measured.debug.trial=measured.debug.busy=false;
    snapshot(&s,&v); assert(v.debug.state==3);
    measured.fault=true; snapshot(&s,&v); assert(v.debug.state==4);
    press(&s,PANEL_KEY_RIGHT); assert(stops==3 && s.panel.page==PANEL_PAGE_STATUS);
    assert(s.panel.debug.choice[0]==0);
}

static void live_debug_status(void)
{
    struct service s=setup();s.panel.debug_enabled=true;measured.available=true;
    press(&s,PANEL_KEY_LEFT);press(&s,PANEL_KEY_LEFT);
    assert(panel_rotate(&s.panel,2)==0);press(&s,PANEL_KEY_ENCODER);
    for(int i=0;i<3;++i)press(&s,PANEL_KEY_DOWN);
    assert(panel_rotate(&s.panel,1)==0);press(&s,PANEL_KEY_OK);
    assert(debug_starts==2 && debug_relay==2 && debug_wave);
    measured.debug.trial=measured.debug.busy=measured.debug.wave=true;
    measured.debug.coils=2;measured.debug.seconds=9;
    measured.debug.blocked=OUTPUT_REASON_BIT(OUTPUT_REASON_RELAYS);
    update_output(&s,true);
    for(int i=0;i<3;++i)press(&s,PANEL_KEY_UP);
    assert(panel_rotate(&s.panel,-2)==0);update_output(&s,true);
    measured.signal.reading.time_ms=clock_ms;
    struct view_snapshot v=render(&s,"1.250","12.340");
    assert(v.debug.relay==0 && v.debug.coils==2 && stops==2);
    assert(!strcmp(relay_text,"OFF?"));
    assert(v.debug.state==2 && !strcmp(wave_text,"ON") && v.reason==OUTPUT_REASON_NONE);
    for(int i=0;i<3;++i)press(&s,PANEL_KEY_DOWN);
    press_mask(&s,BIT(PANEL_KEY_UP)|BIT(PANEL_KEY_ENCODER));
    assert(stops==3 && debug_starts==2 && s.panel.debug.field==3);
}

static void trial_rearm(void)
{
    for(int dac=0;dac<2;++dac) {
        struct service s=setup();s.panel.debug_enabled=true;
        measured.available=measured.debug.dac_available=true;
        press(&s,PANEL_KEY_LEFT);
        if(!dac) {
            press(&s,PANEL_KEY_LEFT);panel_rotate(&s.panel,2);press(&s,PANEL_KEY_OK);
            measured.debug.dac_available=false;
        }
        while(s.panel.debug.field<3)press(&s,PANEL_KEY_DOWN);
        assert(panel_rotate(&s.panel,1)==0);update_output(&s,true);
        assert(s.panel.debug.draft==1);
        measured.available=measured.debug.dac_available=false;
        measured.blocked=measured.debug.blocked=OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR);
        s.raw_panel|=BIT(7);update_output(&s,true);
        s.raw_panel&=~BIT(7);measured.available=true;measured.debug.dac_available=dac;
        measured.blocked=measured.debug.blocked=0;update_output(&s,true);
        struct view_snapshot v;snapshot(&s,&v);
        assert(!v.debug.pending && s.panel.debug.draft==0);
        unsigned int before=debug_starts;
        press(&s,PANEL_KEY_OK);assert(debug_starts==before);
        assert(panel_rotate(&s.panel,1)==0);press(&s,PANEL_KEY_OK);
        assert(debug_starts==before+1 && debug_wave && debug_relay==(dac?0:2));
    }
}

#endif

static void manual_selection(void)
{
    struct service s=setup(); measured.available=true;
    s.panel.apparent_mva=1000; update_output(&s,true);
    press(&s,PANEL_KEY_RIGHT); assert(s.panel.field==PANEL_RANGE);
    assert(panel_rotate(&s.panel,3)==0);
    struct view_snapshot v; snapshot(&s,&v);
    assert(v.values[VIEW_RANGE_CHOICE].value==10 && !v.values[VIEW_RANGE].valid);
    press(&s,PANEL_KEY_ENCODER); assert(stops==1 && starts==0 && s.panel.range==2);
    for(unsigned int i=0;i<4;++i) press(&s,PANEL_KEY_DOWN);
    assert(s.panel.field==PANEL_OUTPUT && panel_rotate(&s.panel,1)==0);
    press(&s,PANEL_KEY_OK); assert(starts==1 && requested_range==2);
    measured.active=measured.running=true; measured.range=2; update_output(&s,true);
    for(unsigned int i=0;i<4;++i) press(&s,PANEL_KEY_UP);
    assert(panel_rotate(&s.panel,1)==0); snapshot(&s,&v);
    assert(v.values[VIEW_RANGE].value==10 && v.values[VIEW_RANGE_CHOICE].value==30);
    press(&s,PANEL_KEY_OK); assert(stops==2 && starts==1 && s.panel.range==3);
}

static void reasons(void)
{
    struct service s = setup(); s.panel.page = PANEL_PAGE_SETTINGS;
    measured.blocked = OUTPUT_REASON_BIT(OUTPUT_REASON_OC) | OUTPUT_REASON_BIT(OUTPUT_REASON_OV);
    struct view_snapshot v;
    clock_ms = 0; snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_OC);
    clock_ms = 2000; snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_OV);
    clock_ms = 4000; snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_TARGET);
    s.panel.apparent_mva = 1000; measured.blocked = 0;
    snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_NONE);
    measured.blocked = OUTPUT_REASON_BIT(OUTPUT_REASON_FAULT); measured.error = POWER_ERROR_MATCH;
    snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_COUNT + POWER_ERROR_MATCH - 1);
    measured.error = POWER_ERROR_TARGET; snapshot(&s, &v);
    assert(v.reason == OUTPUT_REASON_COUNT + POWER_ERROR_TARGET - 1);
    measured.error = POWER_ERROR_FEEDBACK; snapshot(&s, &v);
    assert(v.reason == OUTPUT_REASON_COUNT + POWER_ERROR_FEEDBACK - 1);
#if defined(CONFIG_HT_OUTPUT_BENCH)
    s.panel.page = PANEL_PAGE_DAC; s.panel.debug.field = 1;
    measured.blocked = OUTPUT_REASON_BIT(OUTPUT_REASON_NTC2_OPEN);
    measured.debug.blocked = 0; measured.debug.dac_available = true;
    snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_NONE);
    measured.debug.blocked = OUTPUT_REASON_BIT(OUTPUT_REASON_OC);
    snapshot(&s, &v); assert(v.reason == OUTPUT_REASON_OC);
#endif
}
static void automatic_selection(void)
{
    struct service s=setup();measured.available=true;s.panel.apparent_mva=5000;
    update_output(&s,true);press(&s,PANEL_KEY_RIGHT);
    assert(s.panel.range==PANEL_RANGE_AUTO);
    struct view_snapshot v;snapshot(&s,&v);assert(v.values[VIEW_RANGE_CHOICE].value==0);
    press(&s,PANEL_KEY_DOWN);assert(panel_rotate(&s.panel,2)==0);press(&s,PANEL_KEY_OK);
    press(&s,PANEL_KEY_DOWN);press(&s,PANEL_KEY_DOWN);press(&s,PANEL_KEY_DOWN);
    assert(panel_rotate(&s.panel,1)==0);press(&s,PANEL_KEY_OK);
    assert(starts==1 && requested_range==POWER_RANGE_AUTO && s.panel.frequency_hz==8000);
    measured.running=measured.active=true;measured.range=5;measured.frequency=8000;
    update_output(&s,true);snapshot(&s,&v);
    assert(s.panel.range==PANEL_RANGE_AUTO && v.values[VIEW_RANGE].value==300 && v.values[VIEW_FREQUENCY].value==8000);
}
static void clear_controls(void)
{
    struct service s = setup(); measured.fault = measured.clear_needed = true;
    measured.error = POWER_ERROR_OPEN; update_output(&s, true);
    assert(s.dds_failed && event_log_count(&s.log) == 1);
    press(&s, PANEL_KEY_OK); assert(s.panel.field == PANEL_OUTPUT);
    press(&s, PANEL_KEY_ENCODER); assert(clear_requests == 1 && starts == 0 && s.panel.clearing);
    measured.clearing = true; update_output(&s, true);
    struct view_snapshot v; snapshot(&s, &v);
    assert(v.output == VIEW_OUTPUT_CLEARING && v.reason == VIEW_REASON_CLEARING);
    press(&s, PANEL_KEY_OK); assert(clear_requests == 1 && starts == 0);
    measured.clearing = measured.clear_needed = measured.fault = false;
    measured.available = true; measured.clear_count = 1; s.panel.apparent_mva = 1000;
    update_output(&s, true); assert(!s.dds_failed && s.panel.draft_index == 0);
    press(&s, PANEL_KEY_OK); assert(starts == 0 && stops == 1);
    struct event_entry entry; assert(event_log_get(&s.log, 0, &entry) == 0 && entry.kind == EVENT_FAULT_CLEAR);
    measured.fault = measured.clear_needed = true; update_output(&s, true);
    assert(event_log_get(&s.log, 0, &entry) == 0 && entry.kind == EVENT_DDS_FAILED && entry.value == POWER_ERROR_OPEN);
    measured.clear_count = 2; measured.clear_result = -EIO; update_output(&s, true);
    assert(event_log_get(&s.log, 0, &entry) == 0 && entry.kind == EVENT_FAULT_CLEAR_FAILED);
    assert(event_log_count(&s.log) == 4 && starts == 0);
#if defined(CONFIG_HT_OUTPUT_BENCH)
    s.panel.debug_enabled = true; s.panel.page = PANEL_PAGE_DAC; s.panel.debug.field = 3;
    press(&s, PANEL_KEY_OK); assert(clear_requests == 2 && debug_starts == 0);
#endif
}
static void current_mode(void)
{
    struct service s=setup();measured.available=true;
    press(&s,PANEL_KEY_RIGHT);
    while(s.panel.field!=PANEL_MODE)press(&s,PANEL_KEY_DOWN);
    assert(panel_rotate(&s.panel,1)==0);press(&s,PANEL_KEY_OK);
    assert(s.panel.mode==PANEL_CC && stops==1 && starts==0);
    press(&s,PANEL_KEY_DOWN);assert(panel_rotate(&s.panel,125)==0);press(&s,PANEL_KEY_OK);
    assert(s.panel.current_ma==1250 && s.panel.apparent_mva==0 && stops==2);
    update_output(&s,true);assert(s.panel.output_available);
    struct view_snapshot v;snapshot(&s,&v);
    assert(v.mode==PANEL_CC && v.values[VIEW_POWER_CHOICE].value==1250 && v.reason==0);
    press(&s,PANEL_KEY_DOWN);assert(panel_rotate(&s.panel,1)==0);press(&s,PANEL_KEY_OK);
    assert(starts==1 && requested_current==1250 && requested_range==POWER_RANGE_AUTO);
    measured.active=measured.running=true;update_output(&s,true);
    while(s.panel.field!=PANEL_MODE)press(&s,PANEL_KEY_UP);
    assert(panel_rotate(&s.panel,1)==0);press(&s,PANEL_KEY_OK);
    assert(s.panel.mode==PANEL_VA && stops==3 && starts==1);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
#if defined(CONFIG_HT_DRS)
    if (!strcmp(argv[1], "drs_display")) { drs_display(); return 0; }
#endif
    if (!strcmp(argv[1], "battery_source")) { battery_source(); return 0; }
    if (!strcmp(argv[1], "current_mode")) { current_mode(); return 0; }
    if (!strcmp(argv[1], "simultaneous_stop")) { simultaneous_stop(); return 0; }
    if (!strcmp(argv[1], "idle_protection")) { idle_protection(); return 0; }
    if (!strcmp(argv[1], "automatic_selection")) { automatic_selection(); return 0; }
    if (!strcmp(argv[1], "clear_controls")) { clear_controls(); return 0; }
    if (!strcmp(argv[1], "manual_selection")) { manual_selection(); return 0; }
    if (!strcmp(argv[1], "reasons")) { reasons(); return 0; }
    if (!strcmp(argv[1], "standby")) standby();
    else if (!strcmp(argv[1], "measurement_age")) measurement_age();
    else if (!strcmp(argv[1], "output_states")) output_states();
#if defined(CONFIG_HT_OUTPUT_BENCH)
    else if (!strcmp(argv[1], "debug_keys")) debug_keys();
    else if (!strcmp(argv[1], "dac_keys")) dac_keys();
    else if (!strcmp(argv[1], "live_debug_status")) live_debug_status();
    else if (!strcmp(argv[1], "trial_rearm")) trial_rearm();
#endif
    else assert(!"Unknown test");
    printf("PASS %s\n", argv[1]);
    return 0;
}
