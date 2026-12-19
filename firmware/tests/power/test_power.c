#include "core/power.h"
#include "core/rms.h"
#include "drivers/tca9539_safe.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { int64_t now; uint8_t ports[64]; unsigned int count; int fail; int starts, mutes; uint16_t amp, sample_amp; uint32_t frequency; } hw;
static int mute(void *ctx) { (void)ctx; hw.mutes++; hw.amp=hw.sample_amp=0; return hw.fail==1?-1:0; }
static int select_port(void *ctx, uint8_t output)
{
    (void)ctx;
    assert(hw.amp == 0);
    hw.now += 5;
    if(hw.fail==2) return -1;
    assert(hw.count<64); hw.ports[hw.count++]=output; return 0;
}
static int start_signal(void *ctx, uint32_t frequency) { (void)ctx; hw.frequency=frequency; hw.starts++; return hw.fail==3?-1:0; }
static int set_level(void *ctx, uint16_t amp) { (void)ctx; hw.amp=amp; return hw.fail==4?-1:0; }
static int64_t clock_ms(void *ctx) { (void)ctx; return hw.now; }
static struct power initialized(void)
{
    memset(&hw,0,sizeof(hw));
    struct power p;
    const struct power_ops ops={.mute=mute,.select=select_port,.start=start_signal,.level=set_level,.now=clock_ms};
    assert(power_init(&p,&ops)==0);
    return p;
}
static void tick(struct power *p, int64_t dt, bool okay, struct power_reading *r)
{
    hw.now+=dt;
    if(r) {r->time_ms=hw.now;r->sequence++;}
    power_poll(p,okay,r,hw.now);
}
static struct power running(uint8_t range)
{
    struct power p=initialized();
    assert(power_start(&p,range,2000,10000,hw.now)==0);
    for(int i=0;i<4;i++) tick(&p,30,true,NULL);
    assert(p.state==POWER_ZERO && hw.amp==0 && hw.starts==1);
    struct power_reading r={.valid=true};
    tick(&p,50,true,&r);
    assert(p.state==POWER_RUNNING && p.amplitude==0);
    return p;
}
static void sequence(void)
{
    struct power p=running(4);
    assert(hw.count==3 && hw.ports[0]==0 && hw.ports[1]==1 && hw.ports[2]==33);
    power_stop(&p,hw.now); assert(p.state==POWER_STOPPING && hw.amp==0);
    tick(&p,30,true,NULL);assert(p.state==POWER_RELEASE && hw.ports[3]==1);
    tick(&p,30,true,NULL);assert(p.state==POWER_IDLE && hw.ports[4]==0);
}
static void timing(void)
{
    struct power p=initialized();
    assert(power_start(&p,0,2000,1000,0)==0);
    tick(&p,29,true,NULL);assert(hw.count==0);
    tick(&p,1,true,NULL);assert(hw.count==1 && p.deadline==65);
    tick(&p,29,true,NULL);assert(hw.count==1);
    tick(&p,1,true,NULL);assert(hw.count==2);
}
static void all_ranges(void)
{
    for(uint8_t i=0;i<7;i++) {
        struct power p=running(i);
        assert(p.output==(uint8_t)((i>=4?1:0)|(1u<<(i+1))));
    }
    struct power p=initialized();
    assert(power_start(&p,7,2000,1000,0)<0);
    assert(power_start(&p,0,2000,0,0)<0);
    assert(power_start(&p,0,2000,50001,0)<0);
    assert(power_start(&p,0,3000,1000,0)<0 && hw.starts==0);
}
static void stop_stages(void)
{
    for(int phase=0;phase<5;phase++) {
        struct power p=initialized();assert(power_start(&p,6,2000,1000,0)==0);
        for(int n=0;n<phase;n++) tick(&p,30,true,NULL);
        power_stop(&p,hw.now);int starts=hw.starts;
        int64_t end=p.deadline;power_stop(&p,hw.now+10);assert(p.deadline==end);
        tick(&p,30,false,NULL);tick(&p,30,false,NULL);
        assert(p.state==POWER_IDLE && hw.starts==starts && hw.amp==0);
    }
}
static void interlock_stages(void)
{
    for(int phase=0;phase<5;phase++) {
        struct power p=initialized();assert(power_start(&p,4,2000,1000,0)==0);
        for(int n=0;n<phase;n++) tick(&p,30,true,NULL);
        int starts=hw.starts;tick(&p,1,false,NULL);tick(&p,500,true,NULL);
        assert(p.state==POWER_FAULT && p.error==POWER_ERROR_INTERLOCK && hw.amp==0 && hw.starts==starts);
    }
}
static void io_failure(void)
{
    for(int f=1;f<=4;f++) {
        struct power p=initialized();
        if(f==1) hw.fail=f;
        int rc=power_start(&p,3,2000,10000,0);
        if(f==1) {assert(rc<0 && p.state==POWER_FAULT);continue;}
        hw.fail=f;
        for(int n=0;n<4;n++) tick(&p,30,true,NULL);
        struct power_reading r={.valid=true};
        tick(&p,50,true,&r);tick(&p,50,true,&r);
        assert(p.state==POWER_FAULT && p.error==POWER_ERROR_IO && hw.amp==0);
        if(f==2) assert(!p.fault_stopped);
    }
}
static void stale(void)
{
    struct power p=running(3);
    struct power_reading r={.valid=true,.time_ms=hw.now-151,.sequence=1};
    power_poll(&p,true,&r,hw.now);assert(p.state==POWER_FAULT && p.error==POWER_ERROR_SAMPLE);
    p=initialized();assert(power_start(&p,3,2000,1000,0)==0);
    for(int n=0;n<4;n++) tick(&p,30,true,NULL);
    tick(&p,249,true,NULL);assert(p.state==POWER_ZERO);
    tick(&p,1,true,NULL);assert(p.state==POWER_FAULT);
}
static void regulation(void)
{
    struct power p=running(3);
    struct power_reading r={.valid=true};
    for(int n=0;n<200;n++) {
        float va=50.0f*hw.amp*hw.amp/1000000.0f;
        r.apparent_mva=(uint32_t)(va*1000);r.voltage_mv=(uint32_t)(sqrtf(va*30)*1000);
        r.current_ma=(uint32_t)(sqrtf(va/30)*1000);
        tick(&p,50,true,&r);
        assert(p.state==POWER_RUNNING && p.amplitude<=(hw.now-p.started)*2047/1000);
    }
    assert(r.apparent_mva>9500 && r.apparent_mva<10500);
    r.apparent_mva=20000;uint16_t before=p.amplitude;tick(&p,50,true,&r);assert(p.amplitude<before);
}
static void limits(void)
{
    for(int ch=0;ch<3;ch++) {
        struct power p=running(3);struct power_reading r={.valid=true};
        if(ch==0) r.voltage_mv=40667;
        else if(ch==1) r.current_ma=1355;
        else r.apparent_mva=52501;
        tick(&p,50,true,&r);assert(p.error==POWER_ERROR_LIMIT && hw.amp==0);
    }
}
static void open_short(void)
{
    struct power p=running(0);p.amplitude=1000;p.level_milli=1000000;p.started=-3000;p.low_since=hw.now-2100;
    struct power_reading r={.valid=true,.sequence=p.sequence,.voltage_mv=1000};tick(&p,50,true,&r);assert(p.error==POWER_ERROR_OPEN);
    p=running(0);p.started=-1000;r=(struct power_reading){.valid=true,.sequence=p.sequence,.current_ma=1000,.voltage_mv=99};
    tick(&p,50,true,&r);assert(p.error==POWER_ERROR_SHORT);
}
static void continuous(void)
{
    struct power p=running(3);struct power_reading r={.valid=true,.current_ma=577,.voltage_mv=17320,.apparent_mva=10000};
    for(int n=0;n<1300;n++) tick(&p,50,true,&r);
    assert(p.state==POWER_RUNNING && hw.now-p.started>60000);
}
static uint32_t codes[8500];
static bool quantized;
static bool delayed;
static double gain = 15.0, noise_mv, noise_ma;
static void plant_tick(struct power *p, double resistance)
{
    static const double nominal[]={7070,12250,22360,38730,70700,122500,223600};
    uint8_t range=p->range;
    uint16_t code=delayed?hw.sample_amp:hw.amp;hw.sample_amp=hw.amp;
    double voltage=code*2900.0/4095.0/sqrt(2.0)*gain*nominal[range]/14100.0;
    double current=hypot(voltage/resistance,noise_ma);
    voltage=hypot(voltage,noise_mv);
    struct power_reading r={.valid=true,.sequence=p->sequence,
        .voltage_mv=(uint32_t)lround(voltage),.current_ma=(uint32_t)lround(current)};
    r.apparent_mva=(uint32_t)((uint64_t)r.voltage_mv*r.current_ma/1000);
    if(quantized) {
        for(int n=0;n<8500;n++) {
            double wave=1.4142135623730951*sin(6.283185307179586*(n%85)/85.0);
            unsigned int v=(unsigned int)lround(2048+wave*voltage/(5800.0/4095*357806/1612));
            unsigned int i=(unsigned int)lround(2048+wave*current/(5800.0/4095/0.164));
            codes[n]=v|(i<<16);
        }
        struct rms a;rms_reset(&a);assert(rms_add(&a,codes,8500)==0);assert(rms_result(&a,&r)==0);
    }
    tick(p,50,true,&r);
}
static void seek(struct power *p,double resistance)
{
    for(int n=0;n<300 && p->state!=POWER_RUNNING && p->state!=POWER_FAULT;n++) plant_tick(p,resistance);
    if(p->state!=POWER_RUNNING) fprintf(stderr,"match failed load=%g range=%u state=%d error=%d amp=%u time=%u\n",resistance,p->range,p->state,p->error,p->amplitude,(unsigned int)hw.now);
    assert(p->state==POWER_RUNNING && !p->matching);
}
static void auto_nominal(void)
{
    const double loads[]={1,3,10,30,100,300,1000};
    const uint32_t frequencies[]={2000,5000,8000,10000};
    for(uint8_t i=0;i<7;i++) for(size_t f=0;f<4;f++) {
        struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,frequencies[f],1000,0)==0);
        assert(p.range==0 && p.matching);seek(&p,loads[i]);
        assert(p.range==i && hw.frequency==frequencies[f] && p.frequency==frequencies[f]);
        assert(hw.now<15000 && p.session_ms==0);
    }
}
static void auto_quantized(void)
{
    quantized=true;auto_nominal();
}
static void auto_boundaries(void)
{
    const double limits[]={1.732,5.477,17.321,54.772,173.205,547.723};
    for(uint8_t i=0;i<6;i++) for(int side=-1;side<=1;side++) {
        double load=limits[i]*(1.0+0.01*side);
        struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,5000,1000,0)==0);
        seek(&p,load);assert(p.range==i || p.range==i+1);
        uint8_t range=p.range;
        for(int n=0;n<100;n++)plant_tick(&p,load*(n%2?1.01:0.99));
        assert(p.state==POWER_RUNNING && p.range==range && p.rematches==0);
    }
}
static void auto_no_signal(void)
{
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
    struct power_reading r={.valid=true};
    for(int n=0;n<350 && p.state!=POWER_FAULT;n++)tick(&p,50,true,&r);
    assert(p.state==POWER_FAULT && p.error==POWER_ERROR_FEEDBACK && hw.amp==0);
}
static void gain_conversion(void)
{
    assert(power_drive_limit()==1976);
    /* 1Ω/1VA需要1Vrms次级：15倍功放、0.5014匝比，DAC约376mVpp。 */
    assert(power_feedforward(0,1000,1000)>=264 && power_feedforward(0,1000,1000)<=266);
    assert(power_feedforward(6,50000,1000000)==1877);
    assert(power_feedforward(7,1000,1000)==0 && power_feedforward(0,1000,0)==0);
}
static void auto_power_matrix(void)
{
    const double loads[]={1,3,10,30,100,300,1000};
    const uint32_t targets[]={1000,5000,10000,25000,50000};
    const uint32_t frequencies[]={2000,5000,8000,10000};
    delayed=true;
    for(size_t l=0;l<7;++l) for(size_t t=0;t<5;++t) for(size_t f=0;f<4;++f) {
        struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,frequencies[f],targets[t],0)==0);
        seek(&p,loads[l]);
        for(int n=0;n<120;++n) {
            plant_tick(&p,loads[l]);
            if(p.state!=POWER_RUNNING)fprintf(stderr,"regulation failed load=%g target=%u error=%d\n",loads[l],targets[t],p.error);
            assert(p.state==POWER_RUNNING && p.range==l && hw.amp<=power_drive_limit());
        }
        double volts=hw.amp*2.9/4095/sqrt(2.0)*gain*sqrt(50*loads[l])/14.1;
        double va=volts*volts/loads[l];
        assert(fabs(va-targets[t]/1000.0)<targets[t]/1000.0*.04);
        assert(hw.frequency==frequencies[f] && p.rematches==0);
    }
}
static void auto_noise_gain(void)
{
    delayed=true;noise_mv=223;noise_ma=6;
    const double loads[]={1,30,1000};
    const double gains[]={13.5,15.0,16.5};
    for(size_t g=0;g<3;++g) for(size_t l=0;l<3;++l) {
        gain=gains[g];struct power p=initialized();
        assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);seek(&p,loads[l]);
        for(int n=0;n<100;++n)plant_tick(&p,loads[l]);
        assert(p.state==POWER_RUNNING && p.rematches==0);
        double v=hw.amp*2900.0/4095/sqrt(2.0)*gain*sqrt(50*loads[l])/14.1;
        double measured=hypot(v,noise_mv)*hypot(v/loads[l],noise_ma)/1000;
        assert(fabs(measured-1000)<50);
    }
}
static void auto_capacity(void)
{
    delayed=true;
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,50000,0)==0);
    seek(&p,2);
    for(int n=0;n<1300;++n) {
        plant_tick(&p,2);
        assert(p.state==POWER_RUNNING && p.target_mva==50000);
    }
    assert(p.range==1 && p.last_reading.apparent_mva>32000 && p.last_reading.apparent_mva<34000);
    assert(p.last_reading.current_ma<=4080 && hw.amp>0);
    gain=10;p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,50000,0)==0);
    seek(&p,30);
    for(int n=0;n<1300;++n) {
        plant_tick(&p,30);
        assert(p.state==POWER_RUNNING && p.target_mva==50000);
    }
    assert(hw.amp==power_drive_limit() && p.last_reading.apparent_mva>24000 && p.last_reading.apparent_mva<26000);
    for(int n=1;n<=500;++n) {gain=10+5.0*n/500;plant_tick(&p,30);}
    for(int n=0;n<200;++n)plant_tick(&p,30);
    assert(p.state==POWER_RUNNING && p.last_reading.apparent_mva>=49000);
}
static void auto_quantized_regulation(void)
{
    quantized=delayed=true;
    const double loads[]={1,30,1000};
    for(size_t i=0;i<3;++i) {
        struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,10000,50000,0)==0);
        seek(&p,loads[i]);
        for(int n=0;n<120;++n)plant_tick(&p,loads[i]);
        assert(p.state==POWER_RUNNING && p.rematches==0 && p.frequency==10000);
        double v=hw.amp*2.9/4095/sqrt(2.0)*15*sqrt(50*loads[i])/14.1;
        assert(fabs(v*v/loads[i]-50)<2);
    }
}
static void capacity_rematch(void)
{
    delayed=true;
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,8000,30000,0)==0);
    seek(&p,1.6);for(int n=0;n<120;++n)plant_tick(&p,1.6);
    assert(p.state==POWER_RUNNING && p.range==0);
    int64_t session=p.session_ms;
    for(int n=0;n<140 && p.state!=POWER_FAULT;++n)plant_tick(&p,1.9);
    assert(p.state==POWER_RUNNING && p.range==1 && p.rematches==1);
    assert(p.session_ms==session && p.frequency==8000);
}
static void saturation_tolerance(void)
{
    gain=13.5;delayed=true;
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,50000,0)==0);
    seek(&p,30);
    for(int n=0;n<1300;++n)plant_tick(&p,30);
    assert(p.state==POWER_RUNNING && p.error==POWER_ERROR_NONE && p.output!=0);
    assert(hw.amp==power_drive_limit() && p.last_reading.apparent_mva>44000 && p.last_reading.apparent_mva<46000);
}
static void measured_target_tolerance(void)
{
    /* 两次实机记录及电流侧容量边界：反馈达标时不由估算容量判失败。 */
    const struct power_reading readings[]={
        {.valid=true,.voltage_mv=12273,.current_ma=4008,.apparent_mva=49190},
        {.valid=true,.voltage_mv=12285,.current_ma=4010,.apparent_mva=49262},
        {.valid=true,.voltage_mv=11940,.current_ma=4146,.apparent_mva=49503}
    };
    for(int automatic=0;automatic<2;++automatic) for(size_t i=0;i<3;++i) {
        struct power p=running(1);p.automatic=automatic;p.target_mva=50000;
        p.amplitude=hw.amp=868;p.level_milli=868000;p.probe_after=0;
        p.started=hw.now-5000;p.resident_since=p.started;
        struct power_reading r=readings[i];r.sequence=p.sequence;
        for(int n=0;n<40;++n)tick(&p,50,true,&r);
        assert(p.state==POWER_RUNNING && p.error==POWER_ERROR_NONE && p.amplitude>0 && p.amplitude<=868);
        assert(p.range==1 && p.rematches==0);
    }
}
static void capacity_feedback_priority(void)
{
    for(int automatic=0;automatic<2;++automatic) {
        struct power p=running(1);p.automatic=automatic;p.target_mva=50000;
        p.amplitude=hw.amp=870;p.level_milli=870000;p.probe_after=0;
        p.started=hw.now-5000;p.resident_since=p.started;
        struct power_reading r={.valid=true,.voltage_mv=12285,.current_ma=4010,
            .apparent_mva=49262,.sequence=p.sequence};
        for(int n=0;n<5;++n)tick(&p,50,true,&r);
        assert(p.state==POWER_RUNNING);
        r.voltage_mv=12550;r.current_ma=4097;r.apparent_mva=51417;
        uint16_t before=p.amplitude;tick(&p,100,true,&r);
        assert(p.state==POWER_RUNNING && p.amplitude<before);
    }
}
static void target_preserves_limits(void)
{
    for(int automatic=0;automatic<2;++automatic) for(int limit=0;limit<2;++limit) {
        struct power p=running(1);p.automatic=automatic;p.target_mva=50000;
        p.amplitude=hw.amp=870;p.level_milli=870000;p.probe_after=0;
        p.started=hw.now-5000;p.resident_since=p.started;
        struct power_reading r={.valid=true,.sequence=p.sequence};
        if(limit==0) {r.voltage_mv=12900;r.current_ma=3837;r.apparent_mva=49497;}
        if(limit==1) {r.voltage_mv=11500;r.current_ma=4300;r.apparent_mva=49450;}
        for(int n=0;n<10 && p.state!=POWER_FAULT;++n)tick(&p,50,true,&r);
        assert(p.error==POWER_ERROR_LIMIT);
        assert(p.state==POWER_FAULT && p.output==0 && hw.amp==0);
    }
}
static void best_effort_loads(void)
{
    const double loads[]={1.066,3.063,2.0};
    const double gains[]={10,15,32};
    const uint32_t volts[]={7070,12250},amps[]={7070,4080};
    delayed=true;
    for(int automatic=0;automatic<2;++automatic) for(size_t i=0;i<3;++i) for(size_t g=0;g<3;++g) {
        gain=gains[g];struct power p=initialized();
        assert(power_start(&p,automatic?POWER_RANGE_AUTO:0,2000,50000,0)==0);
        seek(&p,loads[i]);
        for(int n=0;n<1300;++n) {
            plant_tick(&p,loads[i]);
            assert(p.state==POWER_RUNNING && p.error==POWER_ERROR_NONE);
            assert(hw.amp<=power_drive_limit());
        }
        assert(p.range<2 && p.target_mva==50000 && p.last_reading.apparent_mva>0);
        assert(p.last_reading.voltage_mv<=volts[p.range] && p.last_reading.current_ma<=amps[p.range]);
        double available=fmin(volts[p.range],power_drive_limit()*2900.0/4095/sqrt(2.0)*gain*volts[p.range]/14100);
        double expected=fmin(available*available/(loads[i]*1000),
            (double)amps[p.range]*amps[p.range]*loads[i]/1000);
        assert(p.last_reading.apparent_mva>expected*.97 && p.last_reading.apparent_mva<=expected*1.01);
        p.target_mva=5000;
        for(int n=0;n<200;++n)plant_tick(&p,loads[i]);
        assert(p.state==POWER_RUNNING && p.last_reading.apparent_mva>=4850 && p.last_reading.apparent_mva<=5150);
        power_stop(&p,hw.now);tick(&p,30,true,NULL);tick(&p,30,true,NULL);
        assert(p.state==POWER_IDLE && hw.amp==0 && p.output==0);
    }
}
static void constant_current(void)
{
    const double loads[]={1,3,10,30,100,300,1000};
    const uint32_t targets[]={1000,700,500,300,100,100,50};
    const uint32_t frequencies[]={2000,5000,8000,10000};
    delayed=true;
    for(int automatic=0;automatic<2;++automatic) for(size_t i=0;i<7;++i) for(size_t f=0;f<4;++f) {
        struct power p=initialized();
        uint32_t target=automatic?1000:targets[i];
        assert(power_start_current(&p,automatic?POWER_RANGE_AUTO:(uint8_t)i,frequencies[f],target,0)==0);
        seek(&p,loads[i]);
        for(int n=0;n<200;++n)plant_tick(&p,loads[i]);
        if(p.state!=POWER_RUNNING)fprintf(stderr,"CC load=%g target=%u error=%d\n",loads[i],targets[i],p.error);
        assert(p.state==POWER_RUNNING && p.target_ma==target && p.frequency==frequencies[f]);
        double expected=fmin(target,sqrt(50/loads[i])*1000);
        assert(fabs(p.last_reading.current_ma-expected)<=2+expected*.03);
        assert(p.last_reading.apparent_mva<=51000);
        power_stop(&p,hw.now);tick(&p,30,true,NULL);tick(&p,30,true,NULL);
        assert(p.state==POWER_IDLE && !hw.amp && !p.output);
    }
}
static void low_current(void)
{
    const double loads[]={1,3,10,30,100,300,1000};
    delayed=true;
    for(int automatic=0;automatic<2;++automatic) for(uint8_t i=0;i<7;++i) {
        for(unsigned int ma=10;ma<=100;ma*=10) {
            struct power p=initialized();
            assert(power_start_current(&p,automatic?POWER_RANGE_AUTO:i,2000,ma,0)==0);
            for(int n=0;n<300;++n) {
                plant_tick(&p,loads[i]);
                assert(p.state!=POWER_FAULT && p.last_reading.current_ma<=ma*105/100+1);
            }
            assert(p.state==POWER_RUNNING && p.range==i && !p.matching);
            assert(fabs((double)p.last_reading.current_ma-ma)<=2);
        }
    }
}
static void low_current_noise(void)
{
    const double loads[]={1,3,10,30,100,300,1000};
    delayed=quantized=true;noise_mv=220;noise_ma=5;
    for(uint8_t i=0;i<7;++i) {
        struct power p=initialized();
        assert(power_start_current(&p,POWER_RANGE_AUTO,2000,100,0)==0);
        for(int n=0;n<300 && p.state!=POWER_FAULT;++n)plant_tick(&p,loads[i]);
        if(i<2) {
            assert(p.error==POWER_ERROR_FEEDBACK && !hw.amp && !p.output);
        } else {
            assert(p.state==POWER_RUNNING && p.range==i && !p.matching);
            assert(p.last_reading.current_ma>=97 && p.last_reading.current_ma<=103);
        }
    }
    struct power p=initialized();
    assert(power_start_current(&p,6,2000,10,0)==0);
    for(int n=0;n<20 && p.state!=POWER_FAULT;++n) {
        plant_tick(&p,1000);assert(hw.amp==0);
    }
    assert(p.error==POWER_ERROR_FEEDBACK && !p.output);
}
static void missing_feedback(void)
{
    /* 启动时即使读数持续刷新，双零或不随激励增长的底噪也不能反复升幅。 */
    for(int automatic=0;automatic<2;++automatic) for(uint8_t i=0;i<7;++i) {
        struct power p=initialized();
        assert(power_start_current(&p,automatic?POWER_RANGE_AUTO:i,2000,10,0)==0);
        struct power_reading r={.valid=true};unsigned int updates=0;
        for(int n=0;n<100 && p.state!=POWER_FAULT;++n) {
            uint16_t before=hw.amp;tick(&p,50,true,&r);
            if(hw.amp>before)++updates;
        }
        assert(updates<=1 && p.error==POWER_ERROR_FEEDBACK && !hw.amp && !p.output);
    }
    for(int automatic=0;automatic<2;++automatic) for(int cc=0;cc<2;++cc) {
        struct power p=initialized();uint8_t range=automatic?POWER_RANGE_AUTO:0;
        assert((cc?power_start_current(&p,range,2000,100,0):power_start(&p,range,2000,50000,0))==0);
        struct power_reading r={.valid=true};unsigned int updates=0;
        for(int n=0;n<100 && p.state!=POWER_FAULT;++n) {
            uint16_t before=hw.amp;r.voltage_mv=before?220:0;tick(&p,50,true,&r);
            if(hw.amp>before)++updates;
        }
        assert(updates<=2 && p.state==POWER_FAULT && !hw.amp && !p.output);
    }
}
static void channel_loss(void)
{
    delayed=true;noise_mv=220;noise_ma=5;
    for(int automatic=0;automatic<2;++automatic) for(int cc=0;cc<2;++cc) {
        for(int fault=0;fault<3;++fault) {
            struct power p=initialized();uint8_t range=automatic?POWER_RANGE_AUTO:3;
            gain=30;
            assert((cc?power_start_current(&p,range,2000,500,0):power_start(&p,range,2000,10000,0))==0);
            seek(&p,30);for(int n=0;n<100;++n)plant_tick(&p,30);
            assert(p.state==POWER_RUNNING && p.range==3 && hw.amp>0);
            struct power_reading r=p.last_reading;
            if(fault==0)r.current_ma=5;
            else {r.voltage_mv=0;if(fault==2)r.current_ma=100;}
            r.apparent_mva=(uint32_t)((uint64_t)r.voltage_mv*r.current_ma/1000);
            uint16_t before=hw.amp;
            for(int n=0;n<3 && p.state!=POWER_FAULT;++n) {
                tick(&p,50,true,&r);assert(hw.amp<=before);
            }
            assert(p.state==POWER_FAULT && p.fault_stopped && !hw.amp && !p.output);
            assert(p.error==(fault==0?POWER_ERROR_OPEN:cc || fault==2?POWER_ERROR_FEEDBACK:POWER_ERROR_SHORT));
        }
    }
}
static void low_impedance_ramp(void)
{
    const uint32_t periods[]={50,20,12,10},hz[]={2000,5000,8000,10000},targets[]={1000,50000};
    for(int g=12;g<=15;g+=3) for(int f=0;f<4;++f) for(int t=0;t<2;++t) {
        struct power p=initialized();
        assert(power_start(&p,0,hz[f],targets[t],0)==0);
        while(hw.now<6000) {
            double mv=hw.amp*2900.0/4095.0/sqrt(2.0)*g*7070.0/14100.0;
            struct power_reading r={.valid=true,.voltage_mv=(uint32_t)lround(hypot(mv,220)),
                .current_ma=(uint32_t)lround(hypot(mv,5)),.sequence=p.sequence};
            r.apparent_mva=r.voltage_mv*r.current_ma/1000;
            tick(&p,periods[f],true,&r);assert(p.state!=POWER_FAULT);
        }
        assert(p.state==POWER_RUNNING && p.last_reading.apparent_mva>=targets[t]*65/100);
        assert(p.last_reading.apparent_mva<=51000);
    }
}
static void current_limits(void)
{
    delayed=true;
    struct power p=initialized();
    assert(power_start_current(&p,0,2000,0,0)<0 && power_start_current(&p,0,2000,7071,0)<0);
    assert(power_start_current(&p,POWER_RANGE_AUTO,2000,2000,0)==0);seek(&p,30);
    for(int n=0;n<1300;++n)plant_tick(&p,30);
    assert(p.state==POWER_RUNNING && p.target_ma==2000 && p.last_reading.current_ma<=1290);
    assert(p.last_reading.apparent_mva>47000 && p.last_reading.apparent_mva<=50000);
    tick(&p,1,false,&p.last_reading);assert(p.error==POWER_ERROR_INTERLOCK && !hw.amp && !p.output);
    p=initialized();assert(power_start_current(&p,0,2000,100,0)==0);seek(&p,1);
    for(int n=0;n<150;++n)plant_tick(&p,1);
    assert(p.state==POWER_RUNNING && p.last_reading.current_ma>=98 && p.last_reading.current_ma<=102);
    struct power_reading r={.valid=true,.voltage_mv=7500,.current_ma=100,.apparent_mva=750,.sequence=p.sequence};
    tick(&p,50,true,&r);assert(p.error==POWER_ERROR_LIMIT && !hw.amp && !p.output);
}
static void unstable_impedance(void)
{
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
    seek(&p,30);for(int n=0;n<120;++n)plant_tick(&p,30);
    const uint32_t currents[]={142,62,100};
    for(size_t i=0;i<3;++i) {
        struct power_reading r={.valid=true,.voltage_mv=10000,.current_ma=currents[i],
            .apparent_mva=10*currents[i],.sequence=p.sequence};
        tick(&p,100,true,&r);
    }
    for(int n=0;n<120;++n)plant_tick(&p,30);
    assert(p.state==POWER_RUNNING && p.range==3 && p.rematches==0);
}
static void zero_requires_new_window(void)
{
    struct power p=initialized();assert(power_start(&p,0,2000,1000,0)==0);
    for(int n=0;n<4;++n)tick(&p,30,true,NULL);
    assert(p.state==POWER_ZERO);
    struct power_reading r={.valid=true,.sequence=1,.time_ms=hw.now-1};
    power_poll(&p,true,&r,hw.now);
    assert(p.state==POWER_ZERO && p.amplitude==0);
    tick(&p,50,true,&r);assert(p.state==POWER_RUNNING);
}
static void startup_diagnosis(void)
{
    for(int reason=0;reason<3;++reason) {
        struct power p=initialized();assert(power_start(&p,0,2000,50000,0)==0);
        for(int n=0;n<4;++n)tick(&p,30,true,NULL);
        struct power_reading r={.valid=true,.sequence=15};
        if(reason==0)r.voltage_mv=3001;
        if(reason==1)r.current_ma=101;
        if(reason==2)r.valid=false;
        tick(&p,reason==2?250:50,true,&r);
        assert(p.state==POWER_FAULT && p.fault_state==POWER_ZERO && p.fault_ms==r.time_ms);
        assert(p.error==(reason==2?POWER_ERROR_FIRST_SAMPLE:POWER_ERROR_ZERO));
        assert(p.last_reading.voltage_mv==r.voltage_mv && p.last_reading.current_ma==r.current_ma);
        assert(p.last_reading.valid==r.valid && p.amplitude==0 && p.output==0);
        struct power_reading stored=p.last_reading;
        r=(struct power_reading){.valid=true};tick(&p,100,true,&r);
        assert(stored.time_ms==p.last_reading.time_ms && stored.sequence==p.last_reading.sequence);
        assert(stored.voltage_mv==p.last_reading.voltage_mv && stored.current_ma==p.last_reading.current_ma);
        assert(stored.valid==p.last_reading.valid);
    }
}
static void auto_timeout(void)
{
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
    tick(&p,15000,true,NULL);assert(p.error==POWER_ERROR_MATCH && hw.amp==0);
}
static void auto_stop(void)
{
    for(int count=0;count<36;count++) {
        struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
        for(int n=0;n<count;n++)plant_tick(&p,1000);
        power_stop(&p,hw.now);int starts=hw.starts;
        tick(&p,30,false,NULL);tick(&p,30,false,NULL);
        assert(p.state==POWER_IDLE && hw.starts==starts && hw.amp==0 && hw.ports[hw.count-1]==0);
    }
}
static void auto_rematch(void)
{
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,8000,1000,0)==0);
    seek(&p,30);int64_t session=p.session_ms;
    for(int n=0;n<25;n++)plant_tick(&p,30);
    for(int change=0;change<4;change++) {
        double load=change%2?30:100;
        for(int n=0;n<300 && p.rematches<change+1 && p.state!=POWER_FAULT;n++)plant_tick(&p,load);
        if(change==3) {assert(p.state==POWER_FAULT && p.error==POWER_ERROR_MATCH && hw.amp==0);break;}
        seek(&p,load);assert(p.range==(change%2?3:4));
        assert(p.session_ms==session && hw.frequency==8000);
        for(int n=0;n<25;n++)plant_tick(&p,load);
    }
}
static void auto_stale(void)
{
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
    for(int n=0;n<5;n++)plant_tick(&p,30);
    assert(p.state==POWER_PROBING);
    struct power_reading r={.valid=true,.sequence=p.sequence,.time_ms=hw.now};
    uint16_t before=hw.amp;power_poll(&p,true,&r,hw.now+10);assert(hw.amp==before);
    power_poll(&p,true,&r,hw.now+151);assert(p.error==POWER_ERROR_SAMPLE && hw.amp==0);
}
static void auto_settle_protection(void)
{
    struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,50000,0)==0);
    while(p.state!=POWER_PROBING)plant_tick(&p,30);
    plant_tick(&p,30);assert(p.probe_after>hw.now && p.amplitude>0);
    struct power_reading r={.valid=true,.sequence=p.sequence,.voltage_mv=1000,.current_ma=40,.apparent_mva=40};
    for(int n=0;n<3;n++)tick(&p,10,true,&r);
    assert(p.stable==0 && p.range==0 && p.state==POWER_PROBING);
    r.current_ma=6000;r.apparent_mva=6000;tick(&p,10,true,&r);
    assert(p.state==POWER_FAULT && p.error==POWER_ERROR_LIMIT && hw.amp==0 && p.output==0);
}
static void auto_interlock(void)
{
    for(int count=1;count<40;count++) {
        struct power p=initialized();assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
        for(int n=0;n<count;n++)plant_tick(&p,1000);
        tick(&p,1,false,NULL);int starts=hw.starts;
        tick(&p,200,true,NULL);
        assert(p.state==POWER_FAULT && p.error==POWER_ERROR_INTERLOCK && starts==hw.starts && p.output==0);
    }
}
static void rms_scaling(void)
{
    for(int n=0;n<8500;n++) {
        float s=sinf(6.283185307179586f*(n%85)/85.0f);
        unsigned int v=(unsigned int)lroundf(2048+100*s),i=(unsigned int)lroundf(2048+50*s);
        codes[n]=v|(i<<16);
    }
    struct rms a;rms_reset(&a);
    for(int n=0;n<10;n++) assert(rms_add(&a,codes+n*850,850)==0);
    struct power_reading r={0};assert(rms_result(&a,&r)==0);
    assert(r.voltage_mv>22000 && r.voltage_mv<22500 && r.current_ma>302 && r.current_ma<308);
    assert(r.apparent_mva==(uint64_t)r.voltage_mv*r.current_ma/1000);
    assert(rms_add(&a,codes,1)<0);
}
static void rms_clipping(void)
{
    struct rms a;rms_reset(&a);codes[0]=2048u|(4095u<<16);
    assert(rms_add(&a,codes,1)<0);
    for(int i=0;i<8500;i++) codes[i]=1000u|(2048u<<16);
    rms_reset(&a);assert(rms_add(&a,codes,8500)==0);
    struct power_reading r={0};assert(rms_result(&a,&r)<0 && !r.valid);
}
static uint8_t regs[8];
static int read_reg(void *ctx,uint8_t addr,uint8_t reg,uint8_t *v) {(void)ctx;(void)addr;*v=regs[reg];return 0;}
static int write_reg(void *ctx,uint8_t addr,uint8_t reg,uint8_t v) {(void)ctx;(void)addr;regs[reg]=v;return 0;}
static int select_relay(void *ctx,uint8_t output)
{
    int rc=tca9539_set_output(ctx,output);
    return rc ? rc : select_port(NULL,output);
}
static struct power relay_power(struct tca9539 *dev)
{
    struct power p=initialized();
    memset(regs,0,sizeof(regs));
    *dev=(struct tca9539){.addr=0x74,.read_reg=read_reg,.write_reg=write_reg};
    assert(tca9539_init(dev)==0);
    p.ops.ctx=dev;p.ops.select=select_relay;
    return p;
}
static void relay_plant_tick(struct power *p,double load,double voltage_gain,bool stuck_low)
{
    static const uint8_t taps[]={0x02,0x04,0x08,0x10,0x20,0x40,0x80};
    static const double rated[]={7070,12250,22360,38730,70700,122500,223600};
    bool high=(regs[2]&1u) && !stuck_low;
    double voltage=0;
    /* 由实际输出寄存器选择信号通路，不用控制器期望挡位生成反馈。 */
    for(size_t i=0;i<7;++i) if((regs[2]&0xfeu)==taps[i] && high==(i>=4))
        voltage=hw.sample_amp*2900.0/4095.0/sqrt(2.0)*voltage_gain*rated[i]/14100.0;
    hw.sample_amp=hw.amp;
    struct power_reading r={.valid=true,.sequence=p->sequence,
        .voltage_mv=(uint32_t)lround(hypot(voltage,223)),
        .current_ma=(uint32_t)lround(hypot(voltage/load,6))};
    r.apparent_mva=(uint32_t)((uint64_t)r.voltage_mv*r.current_ma/1000);
    tick(p,50,true,&r);
}
static void high_relay_route(void)
{
    const double loads[]={100,300,1000},gains[]={15,12};
    const uint8_t outputs[]={0x21,0x41,0x81};
    for(int automatic=0;automatic<2;++automatic) for(size_t g=0;g<2;++g) for(size_t i=0;i<3;++i) {
        struct tca9539 dev;struct power p=relay_power(&dev);
        assert(power_start(&p,automatic?POWER_RANGE_AUTO:(uint8_t)(i+4),2000,50000,0)==0);
        for(int n=0;n<450 && p.state!=POWER_FAULT;++n)relay_plant_tick(&p,loads[i],gains[g],false);
        assert(p.state==POWER_RUNNING && p.error==POWER_ERROR_NONE && p.range==i+4);
        assert(regs[2]==outputs[i] && dev.output==outputs[i] && p.output==outputs[i]);
        assert(p.last_reading.apparent_mva>(g?34000u:48000u) && p.last_reading.apparent_mva<=51000);
        assert(hw.frequency==2000);
        power_stop(&p,hw.now);
        relay_plant_tick(&p,loads[i],gains[g],false);relay_plant_tick(&p,loads[i],gains[g],false);
        assert(p.state==POWER_IDLE && !hw.amp && !regs[2]);
    }
}
static void high_relay_no_feedback(void)
{
    const double loads[]={100,300,1000};
    for(int automatic=0;automatic<2;++automatic) for(size_t i=0;i<3;++i) {
        struct tca9539 dev;struct power p=relay_power(&dev);
        assert(power_start(&p,automatic?POWER_RANGE_AUTO:(uint8_t)(i+4),2000,50000,0)==0);
        for(int n=0;n<300 && p.state!=POWER_FAULT;++n)relay_plant_tick(&p,loads[i],15,true);
        assert(p.state==POWER_FAULT && p.error==POWER_ERROR_FEEDBACK && p.range>=4);
        assert(p.fault_state==(automatic?POWER_PROBING:POWER_RUNNING));
        bool high_command=false;
        for(unsigned int n=0;n<hw.count;++n)if(hw.ports[n]&0xe0u) {
            assert(hw.ports[n]&1u);high_command=true;
        }
        assert(high_command && p.fault_stopped && !hw.amp && !regs[2]);
        assert(p.last_reading.voltage_mv==223 && p.last_reading.current_ma==6);
        assert(tca9539_verify_output(&dev)==0);
    }
}
static void transformer_rematch(void)
{
    const double loads[]={30,100,30};const uint8_t outputs[]={0x10,0x21,0x10};
    struct tca9539 dev;struct power p=relay_power(&dev);
    assert(power_start(&p,POWER_RANGE_AUTO,2000,1000,0)==0);
    for(size_t i=0;i<3;++i) {
        for(int n=0;n<240 && p.state!=POWER_FAULT;++n)relay_plant_tick(&p,loads[i],15,false);
        assert(p.state==POWER_RUNNING && p.error==POWER_ERROR_NONE && regs[2]==outputs[i]);
        assert(p.rematches==i && p.last_reading.apparent_mva>=970 && p.last_reading.apparent_mva<=1030);
    }
}
static void relay_mutex(void)
{
    struct tca9539 dev={.addr=0x74,.read_reg=read_reg,.write_reg=write_reg};
    assert(tca9539_init(&dev)==0);assert(tca9539_set_output(&dev,2)==0);
    assert(tca9539_set_output(&dev,4)<0 && regs[2]==2);
    assert(tca9539_init(&dev)==0);assert(tca9539_set_output(&dev,6)<0 && regs[2]==0);
    assert(tca9539_init(&dev)==0);assert(tca9539_set_output(&dev,1)==0);
    assert(tca9539_set_output(&dev,33)==0);assert(tca9539_set_output(&dev,2)<0 && regs[2]==33);
    assert(tca9539_init(&dev)==0);assert(tca9539_set_output(&dev,1)==0);
    assert(tca9539_set_output(&dev,33)==0);assert(tca9539_set_output(&dev,0)==0);
    assert(tca9539_verify_output(&dev)==0);
}
int main(int argc,char **argv)
{
    const struct {const char *name;void (*fn)(void);} cases[]={
        {"gain_conversion",gain_conversion},{"auto_power_matrix",auto_power_matrix},
        {"auto_noise_gain",auto_noise_gain},{"auto_capacity",auto_capacity},
        {"auto_quantized_regulation",auto_quantized_regulation},
        {"capacity_rematch",capacity_rematch},{"saturation_tolerance",saturation_tolerance},
        {"measured_target_tolerance",measured_target_tolerance},
        {"capacity_feedback_priority",capacity_feedback_priority},{"target_preserves_limits",target_preserves_limits},
        {"best_effort_loads",best_effort_loads},
        {"constant_current",constant_current},{"current_limits",current_limits},
        {"low_current",low_current},{"low_current_noise",low_current_noise},
        {"channel_loss",channel_loss},{"missing_feedback",missing_feedback},
        {"low_impedance_ramp",low_impedance_ramp},
        {"unstable_impedance",unstable_impedance},{"zero_requires_new_window",zero_requires_new_window},
        {"startup_diagnosis",startup_diagnosis},
        {"high_relay_route",high_relay_route},{"high_relay_no_feedback",high_relay_no_feedback},
        {"transformer_rematch",transformer_rematch},
        {"auto_nominal",auto_nominal},{"auto_quantized",auto_quantized},{"auto_boundaries",auto_boundaries},{"auto_no_signal",auto_no_signal},
        {"auto_timeout",auto_timeout},{"auto_stop",auto_stop},{"auto_rematch",auto_rematch},{"auto_stale",auto_stale},
        {"auto_settle_protection",auto_settle_protection},{"auto_interlock",auto_interlock},
        {"sequence",sequence},{"timing",timing},{"all_ranges",all_ranges},{"stop_stages",stop_stages},
        {"interlock_stages",interlock_stages},{"io_failure",io_failure},{"stale",stale},
        {"regulation",regulation},{"limits",limits},{"open_short",open_short},{"continuous",continuous},
        {"rms_scaling",rms_scaling},{"rms_clipping",rms_clipping},{"relay_mutex",relay_mutex}};
    if(argc==2) for(size_t i=0;i<sizeof(cases)/sizeof(cases[0]);i++) if(!strcmp(argv[1],cases[i].name)) {cases[i].fn();return 0;}
    return 1;
}
