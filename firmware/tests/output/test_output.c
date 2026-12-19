/* 包含真实输出线程和控制器，仅模拟外围IO与调度时钟。 */
#include "mock.h"
#include "../../src/app/output.c"
#include <string.h>
static uint32_t digital = BIT(BOARD_SENSOR)|BIT(BOARD_COIL)|
    (HT_TEST_KSAFE ? 0 : BIT(BOARD_DC)|BIT(BOARD_AC));
static struct signal_snapshot measured;
static bool signal_failed, signal_active, sampling, relay_failure, fault_during_select, cancelled_select;
static bool sample_invalid, freeze_sequence;
static int after_mute_ms;
static uint32_t quiet_mv;
static int tap_delay_ms;
static bool door_at_tap;
static unsigned int tap_requests;
static uint8_t stop_at;
static int observed_stops;
static int signal_error, board_error, starts;
static int sample_delay;
static int64_t sample_age, reading_after;
static uint8_t relay_value;
static uint8_t panel_raw = 0x3f;
static uint16_t amplitude;
static bool ksafe;
static int64_t ksafe_on_ms;
static unsigned int ksafe_rises;
void board_io_ksafe(bool on) {
    if(!HT_TEST_KSAFE) return;
    if(on && !ksafe) {
        assert((relay_value & 0xfe) && !amplitude && !signal_failed && !shut_down);
        ++ksafe_rises;ksafe_on_ms=clock_time;
    }
    ksafe=on;
}
static int clears, clear_error;
static bool old_alarm;
int relay_io_check(void) { return relay_failure ? -EIO : 0; }
int board_io_clear_protection(void) {
    assert(!signal_active && relay_value == 0 && amplitude == 0 && !ksafe);
    ++clears;
    if (clear_error) return clear_error;
    if (old_alarm) digital &= ~(BIT(BOARD_OC) | BIT(BOARD_OV));
    return 0;
}
int board_io_read(uint32_t *value) {if(board_error)return -EIO;*value=digital;return 0;}
bool board_io_has_supply_contacts(void) { return !HT_TEST_KSAFE; }
bool board_io_has_coil_monitor(void) { return !HT_TEST_KSAFE; }
int signal_io_init(void) {sampling=true;return 0;}
int signal_io_stop(void) {
    signal_active=false;sampling=!signal_failed;amplitude=0;
    reading_after=clock_time+after_mute_ms;
    return 0;
}
void signal_io_fault(void) {signal_failed=true;(void)signal_io_stop();}
bool signal_io_failed(void) {return signal_failed;}
int signal_io_recover(void) {
    assert(!signal_active && !relay_value);
    if(signal_error)return -EIO;
    signal_failed=false;sampling=true;reading_after=clock_time+sample_delay;return 0;
}
int signal_io_start(uint32_t hz) {
    assert(hz==2000);if(signal_failed)return -EIO;
    if(HT_TEST_KSAFE && (relay_value & 0xfe))
        assert(ksafe && clock_time-ksafe_on_ms>=50);
    else assert(!ksafe);
    starts++;signal_active=true;reading_after=clock_time+sample_delay;return 0;
}
int signal_io_poll(struct signal_snapshot *s) {
    if(signal_error || signal_failed)return -EIO;
    static const uint32_t nominal[]={7070,12250,22360,38730,70700,122500,223600};
    uint32_t mv=signal_active?nominal[control.range]*amplitude/2047:quiet_mv;
    measured.reading.voltage_mv=mv;measured.reading.current_ma=mv/30;
    measured.reading.apparent_mva=(uint32_t)((uint64_t)mv*(mv/30)/1000);
    measured.reading.time_ms=clock_time-sample_age;
    if(!freeze_sequence && (clock_time%50==0 || !measured.reading.sequence))measured.reading.sequence++;
    measured.reading.valid=sampling && !sample_invalid && clock_time>=reading_after;
    measured.temperature_ms=clock_time;*s=measured;
    return 0;
}
int dds_io_set_amplitude(uint16_t value) {if(signal_failed)return -EIO;amplitude=value;return 0;}
int relay_io_select(uint8_t value) {
    if(relay_failure)return -EIO;
    if(value!=relay_value)assert(!ksafe);
    relay_value=value;
    if(value & 0xfeu) {
        ++tap_requests;
        if(door_at_tap)output_inputs(panel_raw|BIT(7),true,true);
        clock_time+=tap_delay_ms;
    }
    if(value && fault_during_select)signal_io_fault();
    if(value && value == stop_at) {stop_at=0;cancelled_select=true;output_stop();}
    return 0;
}
static void heartbeat(void) {output_inputs(panel_raw,true,true);}
static void advance(int ms) {steps=ms;if(setjmp(done)==0)run(NULL,NULL,NULL);}
static void setup(void) {
#if defined(CONFIG_HT_OUTPUT_BENCH)
    digital &= ~BIT(BOARD_COIL);
#if !HT_TEST_KSAFE
    panel_raw |= BIT(7);
#endif
#endif
    assert(output_init()==0);heartbeat();between_steps=heartbeat;advance(1);
    assert(published.available && !published.running);
}
static void start_output(void) {assert(output_start(3,2000,1000)==0);advance(4000);assert(published.running && published.range==3);}
static void stop_priority(void) {
    setup();assert(output_start(3,2000,1000)==0);output_stop();
    assert(output_start(3,2000,1000)==-EBUSY);advance(200);
    assert(starts==0 && relay_value==0 && !published.running);
    start_output();output_stop();advance(100);assert(!published.running && relay_value==0);
}
static void interlocks(void) {
    setup();const uint32_t required[]={BIT(BOARD_SENSOR)
#if !HT_TEST_KSAFE
        ,BIT(BOARD_DC)
#endif
#if !defined(CONFIG_HT_OUTPUT_BENCH) && !HT_TEST_KSAFE
        ,BIT(BOARD_COIL)
#endif
    };
    for(size_t i=0;i<sizeof(required)/sizeof(required[0]);i++) {digital^=required[i];advance(1);assert(!published.available);digital^=required[i];}
    const uint32_t faults[]={BIT(BOARD_OC),BIT(BOARD_OV)};
    for(size_t i=0;i<2;i++) {digital|=faults[i];advance(1);assert(!published.available);digital&=~faults[i];}
    digital &= ~BIT(BOARD_AC);advance(1);assert(published.available==!!HT_TEST_KSAFE);
    digital |= BIT(BOARD_BAT);advance(1);assert(published.available);
    for(int i=0;i<3;i++) {measured.temperature.samples[i].status=NTC_SATURATED;advance(1);assert(!published.available);measured.temperature.samples[i].status=NTC_OK;}
    measured.temperature.samples[0].decicelsius=800;advance(1);assert(!published.available);
    measured.temperature.samples[0].decicelsius=799;advance(1);assert(published.available);
    output_inputs(0x7f,true,true);advance(1);assert(!published.available);
    output_inputs(0xbf,true,true);advance(1);
#if defined(CONFIG_HT_OUTPUT_BENCH) && !HT_TEST_KSAFE
    assert(published.available);
#else
    assert(!published.available);
#endif
    output_inputs(0x3f,false,true);advance(1);assert(!published.available);
}
static void stale_ui(void) {
    setup();start_output();between_steps=NULL;int before=feeds;advance(250);
    assert(published.fault && !signal_active && relay_value==0 && starts>=1);
    assert(feeds-before<=2);int stopped_feeds=feeds;advance(100);assert(feeds==stopped_feeds);
    heartbeat();advance(1);assert(!published.available && output_start(3,2000,1000)==-EACCES);
}
static void sample_fault(void) {
    setup();start_output();signal_error=1;advance(1);
    assert(published.fault && !signal_active && amplitude==0 && relay_value==0 && published.range==POWER_RANGE_AUTO);
    assert(!published.signal.reading.valid);
}
static void standby_sampling(void) {
    setup();advance(100);
    assert(sampling && !signal_active && !published.running && starts==0 && relay_value==0);
    assert(published.signal.reading.valid && published.signal.reading.sequence>1);
}
static void standby_board_fault(void) {
    setup();advance(100);assert(published.signal.reading.valid);
    board_error=1;advance(1);
    assert(published.fault && !published.signal.reading.valid && !signal_active && relay_value==0);
}
static void init_failure(void) {
    watchdog_error=-EIO;
    assert(output_init()==-EIO);
    assert(signal_failed && !sampling && !signal_active && !published.ready && published.fault);
    assert(published.error==-EIO && wake==0);
}
static void sample_permission(void) {
    setup();sample_invalid=true;advance(100);
    assert(!published.available && !published.fault && sampling && !signal_active && relay_value==0);
    assert(output_start(3,2000,1000)==-EACCES && published.signal.temperature_ms>0);
    sample_invalid=false;sample_age=150;advance(1);
    assert(!published.available && output_start(3,2000,1000)==-EACCES);
    sample_age=-1;advance(1);
    assert(!published.available && output_start(3,2000,1000)==-EACCES);
    sample_age=149;advance(1);assert(published.available);
    sample_age=0;advance(1);assert(published.available && starts==0 && relay_value==0);
}
static void pending_sample_invalid(void) {
    setup();assert(output_start(3,2000,1000)==0);
    sample_invalid=true;advance(1);
    assert(control.state==POWER_IDLE && !published.fault && !published.available);
    assert(starts==0 && relay_value==0 && !request.pending);
    sample_invalid=false;advance(100);
    assert(published.available && control.state==POWER_IDLE && starts==0);
}
static void first_window_grace(void) {
    setup();sample_delay=60;
    start_output();
    assert(!published.fault && published.running && published.signal.reading.valid);
}
static void preflight_blank(void) {
    setup();after_mute_ms=146;
    assert(output_start(3,2000,1000)==0);advance(140);
    assert(!ksafe && !tap_requests && !starts && !published.fault);
    advance(120);assert(tap_requests==1 && starts==1 && published.running);
    assert(!HT_TEST_KSAFE || ksafe_on_ms>=146);
}
static void preflight_missing(void) {
    setup();assert(output_start(4,2000,1000)==0);
    advance(1);sample_invalid=true;advance(110);
    assert(!tap_requests && !ksafe && !starts && !published.fault);
    advance(160);
    assert(published.fault && published.error==POWER_ERROR_FIRST_SAMPLE);
    assert(!tap_requests && !ksafe_rises && !starts && !relay_value);
}
static void preflight_replay(void) {
    setup();freeze_sequence=true;
    assert(output_start(3,2000,1000)==0);advance(300);
    assert(published.fault && published.error==POWER_ERROR_FIRST_SAMPLE);
    assert(!tap_requests && !ksafe_rises && !starts && !relay_value);
}
static void preflight_residual(void) {
    setup();assert(output_start(3,2000,1000)==0);
    advance(1);quiet_mv=3200;advance(200);
    assert(published.fault && published.error==POWER_ERROR_ZERO);
    assert(!tap_requests && !ksafe_rises && !starts && !relay_value);
}
static void preflight_expired(void) {
    setup();assert(output_start(3,2000,1000)==0);
    advance(1);sample_age=35;tap_delay_ms=110;advance(140);
    assert(published.fault && published.error==POWER_ERROR_INTERLOCK);
    assert(!ksafe_rises && !starts && !relay_value);
    assert(published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_INPUT_STALE));
}
static void preflight_door(void) {
    setup();door_at_tap=true;
    assert(output_start(3,2000,1000)==0);advance(190);
    assert(!ksafe_rises && !starts && !relay_value && published.fault);
    assert(published.error==POWER_ERROR_INTERLOCK && (published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR)));
}
static void settle_loss(void) {
    setup();assert(output_start(3,2000,1000)==0);advance(100);
    assert(tap_requests==1 && !starts);
    sample_invalid=true;advance(1);
    assert(published.fault && !ksafe && !starts && !relay_value);
}
static void auto_recheck(void) {
    setup();assert(output_start(POWER_RANGE_AUTO,2000,1000)==0);
    for(int i=0;i<8000 && !control.changes;++i)advance(1);
    assert(control.changes==1 && control.state==POWER_MUTING && tap_requests==1 && !ksafe);
    sample_invalid=true;advance(300);
    assert(published.error==POWER_ERROR_FIRST_SAMPLE && !ksafe && !relay_value && tap_requests==1);
}
static void protection_race(void) {
    setup();fault_during_select=true;assert(output_start(3,2000,1000)==0);advance(200);
    assert(published.fault && signal_failed && starts==0 && relay_value==0 && !ksafe_rises);
}
static void observe_stop(void) {
    /* 在下一轮消费request.stop之前验证，旧的“下一轮再停”实现必须失败。 */
    if(cancelled_select) {
        assert(control.state==POWER_STOPPING && control.output==relay_value);
        assert(!published.running && !signal_active && amplitude==0);
        assert(!ksafe && !ksafe_rises);
        cancelled_select=false;observed_stops++;
    }
    heartbeat();
}
static void stop_in_flight(void) {
    setup();between_steps=observe_stop;
    const uint8_t ports[]={2,16};
    for(size_t i=0;i<2;i++) {
        stop_at=ports[i];assert(output_start(i == 0 ? 0 : 3,2000,1000)==0);advance(4000);
        assert(!published.fault && !published.running && relay_value==0);
        assert(observed_stops==(int)i+1);
    }
    start_output();output_stop();advance(100);assert(!published.fault && relay_value==0);
}
static void relay_fault(void) {
    setup();start_output();relay_failure=true;protection(NULL,NULL,0);int before=feeds;advance(100);
    assert(published.fault && !control.fault_stopped && !signal_active && feeds==before);
}
static void shutdown_output(void) {
    setup();start_output();output_shutdown();assert(!ksafe);advance(1);
    assert(signal_failed && published.fault && relay_value==0 && output_start(3,2000,1000)==-EACCES);
}
static void enclosure_interlocks(void) {
    setup();start_output();
    digital &= ~BIT(BOARD_COIL);panel_raw |= BIT(7);heartbeat();advance(1);
#if defined(CONFIG_HT_OUTPUT_BENCH) && !HT_TEST_KSAFE
    assert(published.running && !published.fault && signal_active);
    output_stop();advance(200);assert(!published.running && !signal_active && relay_value==0);
    advance(200);assert(!published.running);
#else
    assert(published.fault && !signal_active && relay_value==0);
#endif
}
static void door_recovery(void) {
    setup();start_output();
    unsigned int before=(unsigned int)starts;
    panel_raw|=BIT(7);heartbeat();
    assert(!signal_active && !ksafe);
    advance(1);
    assert(published.fault && (published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR)));
    assert(published.error==POWER_ERROR_INTERLOCK && !relay_value);
    assert(output_clear()==0);advance(1100);
    assert(published.fault && published.clear_result==-EACCES);
    panel_raw&=~BIT(7);heartbeat();advance(500);
    assert(published.fault && !signal_active && starts==(int)before);
    assert(output_clear()==0);advance(300);
    assert(!published.fault && published.available && !signal_active && !ksafe);
    advance(2000);assert(starts==(int)before);
    start_output();assert(published.running);
}
static void door_pulse(void) {
    setup();start_output();
    output_inputs(panel_raw|BIT(7),true,true);heartbeat();
    assert(!ksafe && !signal_active && !published.available);
    advance(1200);
    assert(published.fault && published.error==POWER_ERROR_INTERLOCK);
    assert(published.blocked==(OUTPUT_REASON_BIT(OUTPUT_REASON_FAULT)|OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR)));
    assert(output_clear()==0);advance(280);
    assert(!published.fault && published.available && published.blocked==0 && !ksafe);
}
static void mixed_trip(void) {
    setup();start_output();
    protection(NULL,&oc_callback,0);panel_raw|=BIT(7);heartbeat();advance(10);
    assert(published.error==POWER_ERROR_INTERLOCK && !ksafe && !relay_value);
    assert(output_clear()==0);advance(1100);
    assert(published.fault && published.clear_result==-EACCES);
    panel_raw&=~BIT(7);heartbeat();advance(5);
    assert(published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_OC));
    assert(published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR));
    assert(!(published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_SAMPLE_IO)));
    assert(output_clear()==0);advance(280);assert(published.available && !published.fault && !published.blocked);
}
static void stop_door(void) {
    setup();assert(output_start(4,2000,1000)==0);advance(110);
    assert(relay_value==0x21);output_stop();advance(1);
    panel_raw|=BIT(7);heartbeat();advance(100);
    assert(!published.fault && !ksafe && !relay_value && control.state==POWER_IDLE);
    assert(published.blocked==OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR));
    panel_raw&=~BIT(7);heartbeat();advance(1);
    assert(published.available && !starts);
}
static void assert_tripped(void) {
    advance(1);
    assert(published.fault && !published.available && !signal_active && amplitude==0 && relay_value==0);
    assert(control.fault_stopped && !ksafe && output_start(3,2000,1000)==-EACCES);
    int before=feeds;advance(100);assert(feeds>before);
}
static void running_oc(void) {setup();start_output();digital|=BIT(BOARD_OC);assert_tripped();}
static void running_ov(void) {setup();start_output();digital|=BIT(BOARD_OV);assert_tripped();}
static void running_sensor_loss(void) {setup();start_output();digital&=~BIT(BOARD_SENSOR);assert_tripped();}
static void running_temperature(void) {setup();start_output();measured.temperature.samples[0].decicelsius=800;assert_tripped();}
static void running_ntc_failure(void) {setup();start_output();measured.temperature.samples[2].status=NTC_SATURATED;assert_tripped();}
static void running_enable_release(void) {setup();start_output();panel_raw|=BIT(6);heartbeat();assert_tripped();}
static void protection_irq(void) {setup();start_output();assert(ksafe==!!HT_TEST_KSAFE);protection(NULL,NULL,0);assert(!ksafe && signal_failed && !signal_active && amplitude==0);assert_tripped();}
static void protection_origin(void) {
    setup();start_output();protection(NULL,&oc_callback,0);advance(1);
    assert(published.error==POWER_ERROR_INTERLOCK && (published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_OC)));
    assert(protection_reason==OUTPUT_REASON_BIT(OUTPUT_REASON_OC) && !signal_active && !relay_value);
    assert(output_clear()==0);advance(300);
    assert(!published.fault && !protection_reason && published.clear_result==0);
    start_output();protection(NULL,&ov_callback,0);advance(1);
    assert(published.error==POWER_ERROR_INTERLOCK && (published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_OV)));
    assert(!signal_active && !relay_value);
}

#if defined(CONFIG_HT_OUTPUT_BENCH)
static void trial_missing(void) {
    setup();assert(output_debug(6,2000,25,true)==0);
    advance(1);sample_invalid=true;advance(130);
    assert(!tap_requests && !ksafe && !starts && !published.fault);
    advance(150);
    assert(published.fault && published.error==POWER_ERROR_FIRST_SAMPLE);
    assert(!tap_requests && !ksafe_rises && !starts && !relay_value);
}
static void trial_door(void) {
    setup();assert(output_debug(6,2000,25,true)==0);advance(500);
    assert(ksafe && signal_active && published.debug.wave);
    output_inputs(panel_raw|BIT(7),true,true);heartbeat();advance(1);
    assert(!ksafe && !signal_active && !published.debug.dac_available && !relay_value);
    assert(published.error==POWER_ERROR_INTERLOCK && (published.debug.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR)));
    assert(output_clear()==0);advance(300);
    assert(!published.fault && published.debug.dac_available && !ksafe && !relay_value);
}
static void trial_stop_door(void) {
    setup();assert(output_debug(6,2000,25,true)==0);advance(500);
    assert(ksafe && signal_active);output_stop();advance(1);
    panel_raw|=BIT(7);heartbeat();advance(100);
    assert(!published.fault && !ksafe && !relay_value && !signal_active && !published.debug.busy);
}
static void trial_stale(void) {
    setup();assert(output_debug(2,2000,25,true)==0);advance(500);
    between_steps=NULL;advance(150);
    assert(published.fault && published.error==POWER_ERROR_INTERLOCK && !ksafe && !relay_value);
    between_steps=heartbeat;heartbeat();advance(5);
    assert((published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_INPUT_STALE)) && published.clear_needed);
    assert(output_clear()==0);advance(300);
    assert(published.available && !published.fault && !signal_active && !ksafe);
}
static void debug_cycle(void) {
    setup();assert(output_debug(2,2000,25,false)==0);advance(200);
    assert(published.debug.busy && relay_value==2 && !signal_active && !ksafe);
    assert(output_start(3,2000,1000)==-EBUSY);
    assert(output_debug(2,2000,25,true)==0);advance(500);
    assert(published.debug.wave && amplitude==17 && signal_active && !published.running && ksafe);
    advance(10100);assert(!published.debug.busy && relay_value==0 && amplitude==0 && !ksafe);
    assert(output_debug(8,2000,25,true)==0);advance(50);
    assert(published.debug.trial && !published.debug.wave);
    output_stop();advance(500);
    assert(!published.debug.busy && relay_value==0 && !signal_active);
    start_output();assert(output_debug(2,2000,25,true)==-EBUSY);
}
static void debug_fault(void) {
    setup();assert(output_debug(2,2000,25,true)==0);advance(500);
    protection(NULL,NULL,0);advance(1);
    assert(published.fault && !published.debug.wave && relay_value==0 && !signal_active);
    assert(output_debug(2,2000,25,true)==-EACCES);
}
static void debug_disconnect(void) {
    setup();assert(output_debug(8,2000,25,true)==0);advance(500);
    output_inputs(panel_raw,false,true);advance(100);
    assert(!published.debug.busy && !signal_active && relay_value==0);
    advance(500);assert(!published.debug.busy);
}
static void dac_open_ntc(void) {
    setup();measured.temperature.samples[0].status=NTC_SATURATED;
    measured.temperature.samples[0].raw=NTC_ADC_MAX;advance(1);
    assert(!published.available && published.debug.dac_available);
    assert(output_start(3,2000,1000)==-EACCES);
    assert(output_debug(2,2000,25,true)==-EACCES);
    assert(output_debug(0,2000,25,false)==-EACCES);
    assert(output_debug(0,2000,25,true)==0);advance(500);
    assert(published.debug.wave && relay_value==0 && amplitude==17);
    advance(10100);assert(!signal_active && relay_value==0 && !published.debug.busy);
    assert(!published.available && published.debug.dac_available);
}
static void dac_guards(void) {
    setup();measured.temperature.samples[0].status=NTC_SATURATED;
    measured.temperature.samples[0].raw=NTC_ADC_MAX;advance(1);
    sample_invalid=true;advance(1);assert(!published.debug.dac_available);
    sample_invalid=false;advance(1);assert(published.debug.dac_available);
    measured.temperature.samples[1].status=NTC_SHORT;advance(1);
    assert(!published.debug.dac_available && output_debug(0,2000,25,true)==-EACCES);
    measured.temperature.samples[1].status=NTC_OK;
    measured.temperature.samples[1].decicelsius=800;advance(1);
    assert(!published.debug.dac_available);
    measured.temperature.samples[1].decicelsius=250;
    digital|=BIT(BOARD_OC);advance(1);assert(!published.debug.dac_available);
    digital&=~BIT(BOARD_OC);advance(1);assert(published.debug.dac_available);
    assert(output_debug(0,2000,25,true)==0);advance(500);
    output_stop();advance(100);assert(!signal_active && relay_value==0);
    assert(output_debug(0,2000,25,true)==0);advance(500);
    measured.temperature.samples[1].decicelsius=800;advance(100);
    assert(!signal_active && relay_value==0 && !published.debug.busy);
}
static void dac_relay_guard(void) {
    setup();assert(output_debug(2,2000,25,false)==0);advance(200);
    assert(relay_value==2 && !published.debug.dac_available);
    assert(output_debug(0,2000,25,true)==-EACCES);
    output_stop();advance(100);assert(published.debug.dac_available);
    assert(output_debug(0,2000,25,true)==0);advance(500);
    protection(NULL,NULL,0);advance(1);
    assert(!signal_active && relay_value==0 && !published.debug.dac_available);
}
static void dac_one_volt(void) {
    setup();assert(output_debug(2,2000,1000,true)==-EINVAL);
    assert(output_debug(0,2000,1000,false)==-EINVAL);
    assert(output_debug(0,2000,1000,true)==0);advance(500);
    assert(published.debug.wave && amplitude==706 && relay_value==0 && !published.running);
    advance(10000);assert(!signal_active && amplitude==0 && relay_value==0 && !published.debug.busy);
}
#endif
static void blocking_reasons(void) {
    setup();
    digital |= BIT(BOARD_OC) | BIT(BOARD_OV); advance(1);
    assert(published.blocked == (OUTPUT_REASON_BIT(OUTPUT_REASON_OC) | OUTPUT_REASON_BIT(OUTPUT_REASON_OV)));
    digital &= ~(BIT(BOARD_OC) | BIT(BOARD_OV));
    measured.temperature.samples[1].status = NTC_SATURATED;
    measured.temperature.samples[1].raw = NTC_ADC_MAX; advance(1);
    assert(published.blocked == OUTPUT_REASON_BIT(OUTPUT_REASON_NTC2_OPEN));
#if defined(CONFIG_HT_OUTPUT_BENCH)
    assert(published.debug.blocked == 0 && published.debug.dac_available);
#endif
    measured.temperature.samples[1].status = NTC_SHORT; advance(1);
    assert(published.blocked == OUTPUT_REASON_BIT(OUTPUT_REASON_NTC2_INVALID));
    measured.temperature.samples[1].status = NTC_OK;
    measured.temperature.samples[2].decicelsius = 800; advance(1);
    assert(published.blocked == OUTPUT_REASON_BIT(OUTPUT_REASON_NTC3_HOT));
    measured.temperature.samples[2].decicelsius = 250;
    sample_invalid = true; advance(1);
    assert(published.blocked == OUTPUT_REASON_BIT(OUTPUT_REASON_SAMPLE_STALE));
    sample_invalid = false; digital &= ~BIT(BOARD_DC); advance(1);
    assert(published.blocked == (HT_TEST_KSAFE ? 0 : OUTPUT_REASON_BIT(OUTPUT_REASON_DC)));
    digital |= BIT(BOARD_DC); advance(1); assert(published.blocked == 0);
    assert(clears == 1 && starts == 0 && relay_value == 0);
#if defined(CONFIG_HT_OUTPUT_BENCH)
    power_fail(&control, POWER_ERROR_MATCH); advance(1);
    assert(published.debug.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_FAULT));
    assert(!(published.debug.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_BUSY)));
#endif
}
static void startup_latch(void) {
    old_alarm = true; digital |= BIT(BOARD_OC) | BIT(BOARD_OV);
    setup(); assert(clears == 1 && published.blocked == 0 && starts == 0);
    digital |= BIT(BOARD_OC); advance(100);
    assert(!published.available && published.blocked == OUTPUT_REASON_BIT(OUTPUT_REASON_OC));
    assert(clears == 1 && starts == 0 && output_init() == -EALREADY);
}
static void latch_failure(void) {
    clear_error = -EIO; assert(output_init() == -EIO);
    assert(!published.ready && published.fault && clears == 1 && starts == 0 && relay_value == 0);
}
static void latch_relay_failure(void) {
    relay_failure = true; assert(output_init() == -EIO);
    assert(!published.ready && clears == 0 && starts == 0);
}
static void manual_range(void) {
    setup();
    assert(output_start(7,2000,1000)==-EINVAL);
    for (uint8_t range=0; range<7; ++range) {
        assert(output_start(range,2000,1000)==0);
        advance(180);
        assert(!control.automatic && !control.matching && control.range==range);
        assert(published.running && published.range==range && !published.matching);
        assert(relay_value==((range>=4?1u:0u)|(1u<<(range+1u))));
        output_stop(); advance(100); assert(relay_value==0 && !published.running);
    }
    assert(!published.fault);
    /* 模拟30Ω负载时仍保持手动1Ω挡，不能跳进自动匹配或自行换挡。 */
    assert(output_start(0,2000,1000)==0); advance(6000);
    assert(published.running && published.range==0 && !published.matching && !published.fault);
    assert(!control.automatic && control.changes==0 && control.rematches==0);
    output_stop(); advance(100); assert(relay_value==0 && !published.running);
}
static void automatic_range(void) {
    setup();assert(output_start(POWER_RANGE_AUTO,2000,1000)==0);advance(8000);
    assert(published.running && !published.fault && published.range==3 && control.automatic);
    assert(published.frequency==2000 && control.target_mva==1000 && relay_value==16);
    output_stop();advance(100);assert(!signal_active && relay_value==0);
}
static void automatic_interlocks(void) {
    setup();uint8_t saved=panel_raw;
    panel_raw|=BIT(7);heartbeat();advance(1);
#if !defined(CONFIG_HT_OUTPUT_BENCH) || HT_TEST_KSAFE
    assert(!published.available && (published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_DOOR)));
    assert(output_start(POWER_RANGE_AUTO,2000,1000)==-EACCES);
#else
    assert(published.available);
#endif
    panel_raw=saved;digital&=~BIT(BOARD_COIL);heartbeat();advance(1);
#if !defined(CONFIG_HT_OUTPUT_BENCH) && !HT_TEST_KSAFE
    assert(!published.available && (published.blocked & OUTPUT_REASON_BIT(OUTPUT_REASON_COIL)));
    assert(output_start(POWER_RANGE_AUTO,2000,1000)==-EACCES);
#else
    assert(published.available);
#endif
    digital|=BIT(BOARD_COIL);advance(1);
    assert(output_start(POWER_RANGE_AUTO,2000,1000)==0);advance(8000);
    assert(published.running && control.automatic);
    panel_raw|=BIT(7);heartbeat();advance(1);
#if !defined(CONFIG_HT_OUTPUT_BENCH) || HT_TEST_KSAFE
    assert(published.fault && published.error==POWER_ERROR_INTERLOCK && !signal_active && !relay_value);
#else
    assert(published.running && !published.fault);
    output_stop();advance(100);assert(!signal_active && !relay_value);
#endif
}
static void clear_fault(void) {
    setup();start_output();protection(NULL,NULL,0);advance(1);
    assert(published.fault && published.clear_needed);
    int before=starts;old_alarm=true;digital|=BIT(BOARD_OC)|BIT(BOARD_OV);
    assert(output_clear()==0 && published.clearing);
    assert(output_clear()==-EBUSY && output_start(0,2000,1000)!=0);
    advance(40);assert(published.clearing && published.fault && !relay_value && !signal_active);
    advance(200);assert(!published.clearing && !published.fault && published.available);
    assert(published.clear_count==1 && published.clear_result==0 && clears==2 && starts==before);
    assert(!published.running && !relay_value && sampling && !signal_active);
    advance(1000);assert(starts==before);
    start_output();assert(output_clear()==-EBUSY);
}
static void clear_blocked(void) {
    setup();protection(NULL,NULL,0);digital|=BIT(BOARD_OC);advance(1);
    assert(output_clear()==0);advance(200);
    assert(published.fault && !published.clearing && published.clear_result==-EACCES);
    assert(clears==2 && starts==0 && !relay_value && !signal_active);
    advance(1500);assert(clears==2 && published.clear_count==1);
    digital&=~BIT(BOARD_OC);assert(output_clear()==0);advance(300);
    assert(!published.fault && published.clear_count==2 && published.clear_result==0);
}
static void clear_cancel(void) {
    setup();power_fail(&control,POWER_ERROR_OPEN);advance(1);
    assert(output_clear()==0);output_stop();advance(200);
    assert(published.fault && published.clear_result==-ECANCELED && clears==1);
    assert(output_clear()==0);advance(50);output_stop();advance(200);
    assert(published.fault && published.clear_result==-ECANCELED && clears==2);
    assert(!relay_value && !signal_active && starts==0);
    assert(output_clear()==0);advance(50);output_shutdown();advance(200);
    assert(published.fault && output_clear()==-EACCES && starts==0);
}
static void clear_sample(void) {
    setup();power_fail(&control,POWER_ERROR_OPEN);advance(1);
    sample_invalid=true;assert(output_clear()==0);advance(1100);
    assert(published.fault && published.clear_result==-ETIMEDOUT && starts==0);
    sample_invalid=false;panel_raw|=BIT(6);heartbeat();
    assert(output_clear()==0);advance(300);
    assert(!published.fault && !published.available && published.clear_result==0);
    assert(published.blocked==OUTPUT_REASON_BIT(OUTPUT_REASON_ENABLE));
}
static void clear_io(void) {
    setup();power_fail(&control,POWER_ERROR_OPEN);advance(1);relay_failure=true;
    assert(output_clear()==0);advance(200);
    assert(published.fault && published.clear_result==-EIO && clears==1);
    relay_failure=false;signal_error=1;assert(output_clear()==0);advance(200);
    assert(published.fault && published.clear_result==-EIO && clears==2);
    signal_error=0;assert(output_clear()==0);advance(80);protection(NULL,NULL,0);advance(200);
    assert(published.fault && published.clear_result==-EIO && !signal_active && !relay_value);
    assert(output_clear()==0);advance(300);assert(!published.fault && starts==0);
}
static void current_output(void) {
    setup();
    assert(output_start_current(3,2000,0)==-EINVAL && output_start_current(3,2000,7071)==-EINVAL);
    assert(output_start_current(3,2000,500)==0);
    output_stop();advance(200);assert(!published.active && !starts && !relay_value);
    assert(output_start_current(3,2000,500)==0);advance(4000);
    assert(published.running && published.target_ma==500 && control.target_ma==500);
    assert(published.signal.reading.current_ma>=485 && published.signal.reading.current_ma<=515);
    assert(output_start(3,2000,1000)==-EBUSY);
    digital|=BIT(BOARD_OC);advance(1);
    assert(published.fault && !signal_active && !relay_value && !amplitude);
}
int main(int argc,char **argv) {
    assert(argc==2);
#define RUN(name) if(!strcmp(argv[1],#name)){name();return 0;}
    RUN(clear_fault) RUN(clear_blocked) RUN(clear_cancel) RUN(clear_sample) RUN(clear_io)
    RUN(automatic_range)
    RUN(current_output)
    RUN(automatic_interlocks)
    RUN(protection_origin)
#if defined(CONFIG_HT_OUTPUT_BENCH)
    RUN(trial_missing) RUN(trial_door) RUN(trial_stop_door) RUN(trial_stale)
    RUN(debug_cycle) RUN(debug_fault) RUN(debug_disconnect)
    RUN(dac_one_volt)
    RUN(dac_open_ntc) RUN(dac_guards) RUN(dac_relay_guard)
#endif
    RUN(manual_range) RUN(blocking_reasons) RUN(startup_latch) RUN(latch_failure) RUN(latch_relay_failure)
    RUN(stop_priority) RUN(interlocks) RUN(stale_ui) RUN(sample_fault)
    RUN(standby_sampling) RUN(standby_board_fault) RUN(init_failure)
    RUN(sample_permission) RUN(pending_sample_invalid) RUN(first_window_grace)
    RUN(preflight_blank) RUN(preflight_missing) RUN(preflight_replay) RUN(preflight_residual)
    RUN(preflight_expired) RUN(preflight_door) RUN(settle_loss) RUN(auto_recheck)
    RUN(door_pulse) RUN(mixed_trip) RUN(stop_door)
    RUN(protection_race) RUN(stop_in_flight) RUN(relay_fault) RUN(shutdown_output)
    RUN(enclosure_interlocks) RUN(running_oc) RUN(running_ov) RUN(running_sensor_loss)
    RUN(door_recovery)
    RUN(running_temperature) RUN(running_ntc_failure) RUN(running_enable_release) RUN(protection_irq)
    return 1;
}
