#include "tt/race_timing.h"
#include "base/ee_math.h"
#include <algorithm>

namespace tt::timing {
using gt3r::ee::int_to_f;

TestGrid TestGrid::from(F length,F start,int offset) {
    const int lap=gt3r::ee::to_int(length.bits);
    if(lap<=0)return {};
    if(offset && start>=F(1) && start<=length-F(1))offset+=gt3r::ee::to_int(start.bits);
    return {offset%lap,offset>0?1+offset/lap:0};
}

// 376C18, 375FB8, 376C88. The US scheduler's 1/60 constant is
// one ULP below the closest host float. Do not round the countdown up.
static constexpr auto frame_time=F::raw(0x3c888888);
// 35EAA0 immediately selects the hold phase for zero delay. In
// 35E938, crossing below zero takes effect on the *following* update.
// Keep the EE step and subtract order, including when a second call
// arrives halfway through the first fade.
void PanelFade::step(F fade_time) {
    if(remaining==F{})return;
    const F rate=F(1.f)/fade_time;
    if(remaining<F{}) {
        level=gt3r::ee::max(F{},level-rate*frame_time);
        if(level==F{})remaining=F{};
        return;
    }
    remaining-=frame_time;
    level=gt3r::ee::min(F(1.f),level+rate*frame_time);
}
// 3526A8, 3527E8 and 3727F0. The countdown blocks new messages in
// its last second. The penalty wins over any simultaneous driver cue.
void StatusLine::step(Record state,bool allowed,bool cone_test) {
    Kind next=None;
    if(allowed) {
        const int penalty=state.byte(0x4d2)?0:(gt3r::u16(state.half(0x62a))+59)/60;
        const int code=state.byte(0x616);
        if(penalty>0) {
            next=Penalty;
            seconds=penalty;
        } else if(code==5)next=Throttle;
        else if(code==6)next=Ready;
        else if((!cone_test && (code==2 || code==3)) || code==4 || code==14 || code==15)next=WrongWay;
    }
    if(next!=None) {
        kind=next;
        cycles=kind==WrongWay?5:-1;
        if(kind==WrongWay)soft=true; // subsequent messages retain these rates
        remaining=kind==Ready || kind==Throttle?F::raw(0x3d23d70a):F::raw(0x3e4ccccc);
    }

    // 359DE0 -> 35E7B0. Re-arming a message changes the period
    // without resetting phase. One update can then span several cycles.
    bool on=false;
    if(cycles) {
        const bool sign=kind==WrongWay;
        const F period=sign?F::raw(0x3e4ccccc):F(1.f);
        phase+=frame_time;
        if(phase>period) {
            phase-=int_to_f(gt3r::ee::to_int(phase/period))*period;
            if(cycles>0)--cycles;
        }
        on=phase<(sign?F::raw(0x3e999999):F(1.f))*period;
    }
    if(!soft)blink=on?F(1.f):F{};
    else {
        const auto rate=F(1.f)/F::raw(on?0x3d4ccccc:0x3dcccccc);
        blink=gt3r::ee::min(F(1.f),gt3r::ee::max(F{},blink+(on?rate:-rate)*frame_time));
    }
    // 35A188 and 35E938. Both fade durations are zero. The
    // transition to fade-out still consumes a full step.
    visible=next!=None || (remaining>=F{} && visible);
    if(visible)remaining-=frame_time;
    else remaining=F{};
}

// 348510 -> 42E888. The sound list at 585F68 maps these IDs to
// the named effects in the disc bank, for both notes and sequences.
const char* ChallengeBoard::effect(Tone tone) {
    switch(tone) {
    case Final:return "count2_s1";
    case Zero:return "count2_s2";
    case Lost:return "chime3";
    case Gap:return "chime2";
    case Count:return "count2_d";
    case Lead:return "reach";
    default:return nullptr;
    }
}

void ChallengeBoard::step(int laps,int crossing,int place,int limit,int ticks,std::optional<int> gap_ms) {
    interval=count=Silent;
    // 38CFB8. The first digit counts laps remaining, including this one.
    auto card=[&](int hold) {
        const int lap=laps-std::max(1,crossing)+1;
        const char digit=lap>=1 && lap<=9?char('0'+lap):' ';
        order=place>=1 && place<=9?std::string{'L',digit,'P',char('0'+place)}
                                :std::string{' ',' ','L',digit};
        fade.remaining=F(float(hold));
    };
    // 355878 -> 38CEE0 -> 38D040 precedes vf29. A gap can ring
    // while a card is up, but cannot displace the visible board.
    if(gap_ms) {
        interval=Gap;
        if(fade.level==F{}) {
            const auto ms=*gap_ms;
            const auto n=((ms<0?-gt3r::s64(ms):ms)+999)/1000;
            card(5);
            urgent=false;
            value=n>=100?" --":std::string(n<10?" ":"")+(ms<0?"+":"-")+std::to_string(n);
        }
    }
    // 3A5A78 -> 38CD20 -> 38D1F8. The first lead tick shows
    // the entire limit. The 60th tick already shows one less.
    const int left=limit && ticks?limit-ticks/60:-1;
    if(left!=seconds) {
        if(left>=0) {
            count=seconds<0?Lead:left==0?Zero:left<4?Final:Count;
            card(3);
            urgent=left<4;
            value=(left<10?" 0":" ")+std::to_string(std::min(left,99));
        } else if(seconds>=0) {
            count=Lost;
            fade.remaining=F(-1.f); // 35EA58 starts fading immediately
        }
        seconds=left;
    }
    fade.step(F(.25f));
}

void RacePanels::call(Cue cue,int number) {
    // 356608 at START, 355DC0 for a lap, 355F78 at a section.
    constexpr auto brief=F::raw(0x40366666);
    place.remaining=cue==Cue::Start?F(8.f):brief;
    if(cue!=Cue::Split)times.remaining=F(8.f);
    if(cue!=Cue::Start) {
        section=cue==Cue::Split?number:0;
        notice.remaining=brief; // 35A188 subtracts 0.15 from 3 seconds
    }
}
void RacePanels::difference(int ms,int laps) {
    // 356368 and 356188 use the second line at y+25 for three
    // seconds. The leader can receive it after its own time faded.
    gap_ms=ms;
    gap_laps=laps;
    gap.remaining=F::raw(0x40366666);
}
void RacePanels::step() {
    times.step();
    place.step();
    notice.step();
    gap.step();
}

void ExitFade::start(float seconds) {
    if(!active())remaining=duration=F(seconds);
}
void ExitFade::replay(u32 steps_left) {
    // 33C310..33C37C, after the recorder has advanced.
    if(active() || steps_left>60)return;
    // With zero left, 376C18 substitutes the literal step. A multiply
    // by 1 rounds a bit lower on the EE.
    remaining=steps_left?int_to_f(steps_left)*frame_time:frame_time;
    duration=F(1.f);
}
void ExitFade::step() {
    if(remaining>F(0.f))remaining=gt3r::ee::max(F(0.f),remaining-frame_time);
}
F ExitFade::light() const {
    return active()?gt3r::ee::min(remaining/duration,F(1.f)):F(1.f);
}
int ExitFade::black() const {
    // 2D2914..2D295C with an unobscured view (R+CFF8 = 1). The
    // delay slot takes the complement. 4702D8 truncates GS ALPHA.FIX.
    const F one(1.f);
    const auto value=light()*one;
    if(value>=one)return 0;
    const auto amount=one-value;
    return 128-gt3r::ee::to_int((one-amount*amount)*F(128.f));
}

// 10AFF0 loads a signed halfword in seconds. At 60 Hz the single
// precision dt*60 at 375FB8 is one tick. The last 180 ticks display
// zero (event 9), followed by the half-second exit fade at 33C878.
void ArcadeClock::arm(int seconds) {
    enabled=seconds>0 && seconds<=32767;
    remaining=enabled?int_to_f(seconds*60+180):F{};
    fade={};
}
void ArcadeClock::step(Record player) {
    if(!enabled)return;
    // 33BD28 -> 33C0E0 -> 37600C. The scheduler multiplies the
    // literal by the frame count, then the clock multiplies by 60.
    // The resulting decrement is slightly less than one EE tick.
    const auto dt=frame_time*F(1.f);
    if(expired()) {
        if(fade.remaining>F{})fade.remaining=gt3r::ee::max(F{},fade.remaining-dt);
    } else if(player.byte(0x4d2))enabled=false; // 355610 -> event 8
    else if(player.half(0x4cc) || player.byte(0x487)!=1) { // 2E6A28
        remaining-=dt*F(60.f);
        if(expired())fade.start();
    }
}
int ArcadeClock::ticks() const {
    return enabled?gt3r::ee::to_int(remaining):-1;
}
int ArcadeClock::display() const {
    return enabled?std::max(0,(ticks()+59)/60-3):-1; // 3554A4 -> 3524D0
}

Rider Rider::read(Record s) {
    return {s(0x4c4),s(0x908),s(0x470),s(0x464),s.half(0x4cc),s.byte(0x4d0),s.word(0x630),
            s.byte(0x461),s.byte(0x486),s.byte(0x487),bool(s.byte(0x4d1)&16),s.byte(0x4d2)!=0};
}

Direction direction(Record s,bool backwards,bool contact) {
    // 300198 consults 5833EC + 8*message. The duration for each of
    // 0/2/5/6 is zero, so none may overwrite a timed message.
    Direction out{s.half(0x6ba),s.byte(0x4d1),s.byte(0x616)};
    const bool writable=!s.byte(0x617);
    const bool player=s.byte(0x486)==0 || s.byte(0x486)==3;
    if(backwards) {
        out.flags|=1;
        if(out.count<3600)++out.count;
        const F speed=gt3r::ee::sqrt(s(0x55c)*s(0x55c)+s(0x560)*s(0x560));
        if(writable && speed>F::raw(0x3fb1c71b) && !contact && player && !s.byte(0x487))
            out.warning=2;
        else if(writable && speed<F::raw(0x3f555554))out.warning=0;
    } else {
        out.flags&=~1;
        if(writable)out.warning=0;
    }
    if(writable && player && s.byte(0x487)==1 && !s.byte(0x4d2))out.warning=s.byte(0x481)?6:5;
    return out;
}

Pace Pace::setup(Record event,bool enabled) {
    Pace p{};
    p.overall=F(1.f);
    if(!enabled) return p;
    auto number=[&](u32 a){return int_to_f(event.byte(a));};
    F pct=F(.01f);
    p.slow=number(0x24)*pct;
    p.start_slow=number(0x25);
    p.full_slow=number(0x26)*F(10.f);
    p.fast=number(0x28)*pct;
    p.start_fast=number(0x29);
    p.full_fast=number(0x2a)*F(10.f);
    p.overall=(event.byte(0x20)?number(0x20):F(100.f))*pct;
    if(event.byte(0x22)==3) {
        p.interval=number(0x70)*F(10.f);
        p.dead=number(0x71);
        p.span=number(0x72);
        p.adjust=number(0x73)*pct;
    }
    return p;
}

Pace Pace::read(Record p) {
    return {p(0),p(4),p(8),p(12),p(16),p(20),p(24),p(28),p(32),p(36),p(40)};
}
std::array<F,11> Pace::values() const {
    return {slow,start_slow,full_slow,fast,start_fast,full_fast,overall,interval,dead,span,adjust};
}

Gap Field::gap(int a,int b) const {
    const auto& x=riders[a]; const auto& y=riders[b];
    Gap g{x.laps()-y.laps(),x.station-y.station};
    if(g.laps>0 && g.metres<F{}) --g.laps,g.metres=g.metres+length;
    else if(g.laps<0 && F{}<g.metres) ++g.laps,g.metres=g.metres-length;
    return g;
}

int Field::compare(int a,int b) const {
    const auto& x=riders[a]; const auto& y=riders[b];
    auto inactive=[](const Rider& r){return r.type && (r.source==1 || r.source==2 || r.driver);};
    if(inactive(x)) return -1;
    if(inactive(y)) return 1;
    if(x.laps()!=y.laps()) return x.laps()>y.laps()?1:-1;
    if(!x.finished && !y.finished) {
        auto at=[](const Rider& r) {return r.type==2?r.distance():r.station;};
        const F left=at(x),right=at(y);
        return left>right?1:left<right?-1:0;
    }
    if(x.finished && y.finished) {
        const auto delta=gt3r::s32(y.stamp-x.stamp);
        return (delta>0)-(delta<0);
    }
    return x.finished==finish_first?1:-1;
}

void Field::rank() {
    // The exceptional entry rule is asymmetric, so keep the original
    // insertion pass, including its handling of equal keys.
    for(int i=1;i<count;++i) {
        int next=order[i],j=i;
        while(j && compare(order[j-1],next)<0) {
            order[j]=order[j-1];
            --j;
        }
        order[j]=next;
    }
}

namespace {
F speedup(const Pace& p,Gap gap,bool pit) {
    if(pit) return F(1.f);
    if(gap.laps>0 || gap.metres>=p.full_fast) return p.fast+F(1.f);
    if(gap.metres>p.start_fast) return p.fast*((gap.metres-p.start_fast)/(p.full_fast-p.start_fast))+F(1.f);
    return F(1.f);
}
F slowdown(const Pace& p,Gap gap) {
    if(gap.laps>0 || gap.metres>=p.full_slow) return F(1.f)-p.slow;
    if(gap.metres>p.start_slow) return F(1.f)-p.slow*((gap.metres-p.start_slow)/(p.full_slow-p.start_slow));
    return F(1.f);
}
Gap reverse(Gap g) {return {-g.laps,-g.metres};}
F spread(const Pace& p,Gap g,bool mode4) {
    const F error=g.metres-p.interval;
    if(g.laps>0 || error>=p.span) return mode4?p.adjust:F{};
    if(error>p.dead) return mode4?p.adjust*(error-p.dead)/(p.span-p.dead):F{};
    if(error<=-p.span) return -p.adjust;
    if(error<-p.dead) return p.adjust*(error+p.dead)/(p.span-p.dead);
    return {};
}
}

F Field::pair(const Pace& p,int reference,int bike,F chain,F& scale) const {
    auto& r=riders[bike];
    F k(1.f);
    if(!r.finished) {
        Gap d=gap(reference,bike);
        if(d.laps>0 || (d.laps==0 && d.metres>F{})) {
            if(p.fast!=F{}) k=speedup(p,d,r.pit);
        } else if(p.slow!=F{}) k=slowdown(p,reverse(d));
    }
    k=k*chain;
    if(k>F(1.3f)) k=F(1.3f);
    scale=k*p.overall;
    return k;
}

Scales Field::pace(const Pace& p,int mode) const {
    Scales result{};
    auto& out=result.factor;
    int player=0,place=0;
    bool leading=true;
    auto eligible=[&](int i){const auto& r=riders[i];return r.source==2 && !r.pit && !r.finished;};
    for(int i=0;i<count;++i) out[i]=riders[i].scale;
    if(mode<0 || mode>4) return result;
    for(int j=0;j<count;++j) {
        const int i=order[j];
        if((mode>=3 && rolling)?i==0:riders[i].source!=2) {
            player=i;
            place=j;
            break;
        }
        if(eligible(i)) leading=false;
    }
    if(mode<3) {
        for(int j=0;j<count;++j) if(order[j]==player) place=j;
        result.player=player;
        if(mode==1) {
            for(int i=0;i<count;++i) if(i!=player) pair(p,player,i,F(1.f),out[i]);
        } else {
            for(int direction:{-1,1}) {
                F carry(1.f);
                for(int j=place+direction;j>=0 && j<count;j+=direction) {
                    const int i=order[j];
                    carry=pair(p,order[j-direction],i,mode==0?carry:F(1.f),out[i]);
                }
            }
        }
        return result;
    }
    out.fill(F(1.f));
    result.player=player;
    auto candidate=[&](int dir) {
        for(int j=place+dir;j>=0 && j<count;j+=dir)
            if(eligible(order[j]) && (!rolling || order[j]!=0)) return j;
        return -1;
    };
    int anchor=-1;
    F base(1.f);
    if(p.fast==F{} && p.slow==F{}) {
        const int ahead=candidate(-1),behind=candidate(1);
        if(ahead<0) anchor=behind;
        else if(behind<0) anchor=ahead;
        else {
            Gap a=reverse(gap(player,order[ahead])),b=gap(player,order[behind]);
            anchor=(a.laps<b.laps || (a.laps==b.laps && a.metres<b.metres))?ahead:behind;
        }
    }
    if(anchor<0 && p.fast>F{}) {
        for(int j=place+1;j<count;++j) {
            int i=order[j];
            if(!eligible(i) || (rolling && !i)) continue;
            Gap g=gap(player,i);
            if(!leading && (g.laps!=0 || g.metres>=p.full_fast)) continue;
            base=speedup(p,g,false);
            anchor=j;
            break;
        }
    }
    if(anchor<0) {
        anchor=candidate(-1);
        if(anchor>=0 && p.slow>F{}) base=slowdown(p,reverse(gap(player,order[anchor])));
    }
    if(anchor>=0) {
        const int ref=order[anchor];
        result.anchor=ref;
        result.carry=out[ref]=base;
        for(int d:{-1,1}) {
            int near=ref;
            for(int j=anchor+d;j>=0 && j<count;j+=d) {
                int i=order[j];
                if(!eligible(i) || (rolling && !i)) continue;
                if(d>0) out[i]=spread(p,gap(near,i),mode==4)*base+base;
                else out[i]=base*(F(1.f)-spread(p,gap(i,near),mode==4));
                near=i;
            }
        }
    }
    if(p.fast!=F{}) for(int i=0;i<count;++i) {
        const auto& r=riders[i];
        if(i==player || r.source==2 || r.finished || r.pit) continue;
        Gap g=gap(player,i);
        out[i]=g.laps<0?F(1.f):speedup(p,g,r.pit);
        out[player]=g.laps>0?F(1.f):speedup(p,reverse(g),riders[player].pit);
    }
    return result;
}

void Clock::advance(bool held,bool before_line) {
    if(held) return;
    elapsed=std::min(elapsed+50,0x405f7dfdu);
    if(!before_line) race=std::min(race+50,0x405f7dfdu);
}

Progress cross(const Course& road,const Rider& r,F prev,u8 sector,u8 mark,u32 clock,u32 offset) {
    const auto now=r.station;
    const F half=road.length*F(.5f);
    Progress z{r.previous,F{},r.crossings,sector,u8(r.back),mark};
    auto emit=[&](Gate::Kind kind,F part) {
        const auto share=u32(gt3r::ee::to_int((part*F(50.f)).bits));
        const u32 ticks=clock+share+offset,ms=ticks/3;
        z.gates[z.count++]={kind,r.crossings,sector,ticks,ms,ms-r.stamp,50-share,part};
    };
    if(prev<=now) {
        if(prev+half<now) {
            z.reverse=true;
            z.speed=(now-(prev+road.length))*F(60.f);
            z.history=r.previous+road.length;
            z.back=u8(std::min(250,int(u8(r.back+1))));
            return z;
        }
        const F run=now-prev;
        z.speed=run*F(60.f);
        if(z.back || !z.crossings || r.finished) return z;
        auto passed=[&](F station){return prev<station && station<=now;};
        auto inside=[&](F station){return F(1.f)<=station && station<=road.length-F(1.f);};
        if(sector<road.sectors && passed(road.sector[sector])) {
            emit(Gate::Split,(road.sector[sector]-prev)/run);
            ++z.sector;
        }
        if(mark==1 && inside(road.start) && passed(road.start)) {
            emit(Gate::Section,(road.start-prev)/run);
            z.mark=2;
        }
        if(inside(road.goal) && passed(road.goal)) {
            emit(Gate::Goal,(road.goal-prev)/run);
            z.gates[z.count-1].sector=z.sector;
        }
        return z;
    }
    if(!(now+half<prev)) {
        z.reverse=true;
        z.speed=(now-prev)*F(60.f);
        return z;
    }
    z.speed=(now+road.length-prev)*F(60.f);
    z.history=r.previous-road.length;
    if(z.back) {--z.back;return z;}
    if(r.finished) return z;
    z.wrapped=true;
    z.sector=0;
    ++z.crossings;
    const F left=road.length-prev;
    emit(r.crossings?Gate::Lap:Gate::Start,left/(left+now));
    return z;
}

bool ends(int lap,u32 ms,u32 laps,u32 minutes,bool leading,bool leader_done) {
    const u32 limit=minutes*60000u;
    return leader_done || (laps && u32(lap)==laps) || (limit && ms>=limit && leading);
}

int finish_driver(int mode,const Rider& rider,bool open) {
    if(!rider.finished && rider.driver>=2 && rider.driver<=4) return rider.driver;
    if(mode==4) mode=rider.pit?2:0;
    if(open && (mode==0 || mode==3)) mode=1;
    switch(mode) {
        case 1:return 6;
        case 2:return 7;
        case 3:return 5;
        default:return 1;
    }
}


Lap score(const Rider& r,u32 stamp,u32 elapsed,u32 best,int number,u8 flags,int lap,
          u32 laps,u32 minutes,bool leading,bool leader_done,bool open) {
    if(!flags && elapsed<best) {
        best=elapsed;
        number=r.crossings-1;
    }
    bool finish=ends(lap,stamp,laps,minutes,leading,leader_done);
    return {stamp,best,number,finish?finish_driver(3,r,open):r.driver,finish};
}

int Split::record(int rider,int index,u32 ms,u32& last,SectorTime& sector) {
    sector.delta=ms-last;
    last=ms;
    if(sector.delta<sector.best) {
        sector.best=sector.delta;
        sector.best_lap=index;
    }
    if(lap>index) return lap-index;
    if(lap<index) {
        lap=index;
        frozen=count=0;
    }
    if(frozen<0 || frozen>count || count<0 || count>=kField) return 0;
    int pos=count;
    while(pos>frozen && ms<time[pos-1]) {
        time[pos]=time[pos-1];
        --pos;
    }
    // The program shifts times only. It does not move old slot IDs
    // along with them on a same-frame insertion.
    time[pos]=ms;
    slot[pos]=u8(rider);
    ++count;
    return 0;
}

// 2FD098, after all gates and before the rank pass. A bike which
// has slipped behind its crossing rank cannot post a trailing gap.
// Only the rider still in second sends the leader a negative one.
Split::Differences Split::post(std::span<const int> places) {
    Differences result;
    for(int i=frozen;i<count;++i) {
        if(!i || slot[i]>=places.size())continue;
        const int place=places[slot[i]];
        if(i+1>=place)result.events[result.count++]={slot[i],int(time[i]-time[0])};
        if(i==1 && place==2 && slot[0]<places.size())result.events[result.count++]={slot[0],-int(time[1]-time[0])};
    }
    frozen=count;
    return result;
}

} // namespace tt::timing
