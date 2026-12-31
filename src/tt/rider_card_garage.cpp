#include "tt/rider_card.h"

#include "tt/bike_engine.h"
#include "tt/bike_setup.h"
#include "tt/tuning.h"
#include "gt4r/formats/db/car_parts.h"

#include <algorithm>
#include <array>
#include <chrono>

namespace tt::tour::ps2 {
namespace {
using namespace gt3r;
using gt4r::db::SpecDb;
using gt4r::menu::GameState;
using E=gt4r::sim::Equipment;
using std::string;
namespace save=gt4r::save;
constexpr size_t active_index=0x7f90,active_record=0x7fac;
constexpr size_t entry(size_t n) {return 0x290+32*n;}

void require(bool pass,const string& why) {
    if(!pass)throw FormatError(why);
}

// 4070B8 uses 406918 and 406A10. Only these parts appear on stock TT
// bikes. TT has its own sheet stride, but keeps Online's ownership bits.
void stock_parts(Bytes& record,SpecDb& db,const E& stock) {
    struct Part { E::Slot slot; unsigned offset,bit,count; };
    static constexpr Part parts[]={
        {E::Brake,2,0,2},{E::BrakeController,2,2,2},{E::Suspension,14,4,5},
        {E::Ascc,2,9,2},{E::Tcsc,2,11,2},{E::Drivetrain,14,17,2},
        {E::Gear,34,19,4},{E::TurbineKit,8,27,6},{E::Muffler,6,44,4},
        {E::Clutch,2,48,4},{E::Lsd,2,58,6},{E::FrontTire,58,64,13},{E::RearTire,56,77,13}
    };
    for(const auto& p:parts) {
        const auto id=stock.part(p.slot);
        if(id==gt4r::db::kNoPart)continue;
        auto row=gt4r::db::part_row(db,id);
        require(row.size()>p.offset,"Missing TT stock part.");
        const unsigned category=row[p.offset];
        if(category>=p.count)continue;
        const auto bit=p.bit+category;
        record.at(0x4d4+bit/8)|=u8(1u<<(bit%8));
    }
}

// 3FB500. Update only the displayed power and weight. The two other
// bits at the front are occupied and has stored equipment, respectively.
void figures(Bytes& data,size_t at,SpecDb& db,const E& eq) {
    const auto car=db.table("GENERIC_CAR")->row(rd32(eq.bytes,0));
    require(car.size()==27,"Missing TT model.");
    u64 display=0;
    if(!(car[0x14]&8)) {
        const auto spec=bike_spec(db,eq);
        const int ps=ee::to_int(bike_figures(spec).ps*gt4r::sim::F(100.f));
        display=((u64(ps)&0x3ffff)<<9)|((u64(spec.weight_kg())&0x1fff)<<32);
    }
    constexpr u64 mask=(u64(0x3ffff)<<9)|(u64(0x1fff)<<32);
    write_le<u64>(data,at+8,(rd64(data,at+8)&~mask)|display);
}

void reset_entry(Bytes& data,size_t at) {
    std::fill_n(data.begin()+at,32,0);
    write_le<u64>(data,at,~u64(0));
    write_le<u32>(data,at+24,0x1ffff);
}

// Preserve all occupied places on removal, then allocate the lowest
// free slot to each addition. A new award starts with no ride history.
void allocate(const Progress& before,Progress& after,Bytes& data) {
    std::array<bool,GameState::kGarageSize> used{};
    for(auto& [label,colors]:after.garage)for(auto& [paint,b]:colors)if(b.place>=0) {
        require(before.owns(label,paint) && before.garage.at(label).at(paint).place==b.place,
                "Unexpected change of garage slot.");
        used.at(b.place)=true;
    }
    for(const auto& [label,colors]:before.garage)for(const auto& [paint,b]:colors)
        if(!used.at(b.place))reset_entry(data,entry(b.place));
    auto next=used.begin();
    for(auto& [label,colors]:after.garage)for(auto& [paint,b]:colors)if(b.place<0) {
        next=std::find(next,used.end(),false);
        require(next!=used.end(),"The TT garage is full.");
        b.place=int(next-used.begin());
        b.acquired=GameState::kFirstDay+(after.days&0xffffff);
        ++next;
    }
    auto& current=after.garage.at(after.selected).at(after.selected_paint);
    if(before.selected!=after.selected || before.selected_paint!=after.selected_paint) {
        // 3FBC08, just once for the switch committed to this card.
        for(auto& [label,colors]:after.garage)for(auto& [paint,b]:colors)
            if(b.ride_rank<current.ride_rank)++b.ride_rank;
        current.ride_rank=0;
    }
    write_le<u32>(data,active_index,current.place);
}

struct Garage {
    const Rider& base;
    SpecDb& db;
    const Events& book;
    Bytes& data;
    Bytes& garage;

    void put(const string& label,int paint,const Owned& b,const Owned* prev) {
        const auto at=entry(b.place);
        const bool active=rd32(data,active_index)==u32(b.place);
        const bool riding=prev && rd32(base.payload,active_index)==u32(b.place);
        const bool stored=prev && (data[at+8]&2);
        const bool sheets=!prev || prev->slot!=b.slot || prev->setups!=b.setups || prev->plate!=b.plate;
        if(!prev) {
            reset_entry(data,at);
            write_le<u32>(data,at+8,1u|(u32(paint)<<2));
            write_le<u32>(data,at+16,(b.acquired-GameState::kFirstDay)&0xffffff);
        }
        if(!prev || prev->ride_rank!=b.ride_rank || prev->plate!=b.plate) {
            const auto number=b.plate<0?127:b.plate;
            write_le<u32>(data,at+24,(rd32(data,at+24)&~0x1ffffu)|u32(b.ride_rank)|(u32(number)<<10));
        }
        if(!sheets && active==riding)return;
        auto stock=stock_bike(db,label);
        stock.set_b(0x18,u8(paint));
        stock.set_b(0x166,book.bikes.at(label).no_wear);
        if(!prev)write_le<u64>(data,at,stock.part(E::Car));
        // 3FBAC0 synthesizes untouched stock bikes from their summaries.
        // Leave them in that state until they have a sheet or are ridden.
        if(!active && !riding && !stored && b.slot==0 && b.setups==Owned{}.setups) {
            if(!prev)figures(data,at,db,stock);
            return;
        }
        Bytes record;
        if(riding)record.assign(base.payload.begin()+active_record,base.payload.begin()+active_record+record_size);
        else if(stored)record=base.stored_bike(b.place);
        const bool fresh=record.empty();
        if(fresh) {
            record.resize(record_size);
            std::fill_n(record.begin()+0x4b0,32,0xff);
            stock_parts(record,db,stock);
            // 4087CC -> 2E4588 copies the no-wear flag to the condition.
            record[0x4f4]=stock.b(0x166);
        }
        for(size_t i=0;i<3;++i) {
            const size_t start=0x190*i;
            if(fresh || prev->setups[i]!=b.setups[i]) {
                auto eq=tour::apply(db,stock,b.setups[i]);
                if(fresh)std::copy(eq.bytes.begin(),eq.bytes.end(),record.begin()+start);
                else {
                    // Keep the original's unused gear positions, condition
                    // data and settings outside the scope of the editor.
                    auto old=tour::apply(db,stock,prev->setups[i]);
                    for(size_t j=0;j<eq.bytes.size();++j)
                        if(eq.bytes[j]!=old.bytes[j])record[start+j]=eq.bytes[j];
                }
            }
            if(fresh || prev->plate!=b.plate)record[start+NumberPlate]=u8(b.plate);
        }
        write_le<u32>(record,0x4d0,b.slot);
        if(fresh || b.slot!=prev->slot || b.active()!=prev->active()) {
            E eq;
            std::copy_n(record.begin()+0x190*b.slot,eq.bytes.size(),eq.bytes.begin());
            figures(data,at,db,eq);
        }
        if(active)std::copy(record.begin(),record.end(),data.begin()+active_record);
        if(!sheets && stored && !riding)return; // newly selected, already stored
        const auto stamp=std::chrono::system_clock::now().time_since_epoch().count();
        const auto slot=save::encode_slot(record,rd32(base.payload,active_index+4),u32(b.place),u32(stamp),base.coding);
        constexpr auto stride=save::slot_size(record_size);
        const size_t start=64+stride*b.place;
        require(slot.size()==stride && start+stride<=garage.size(),"Invalid TT garage record.");
        std::copy(slot.begin(),slot.end(),garage.begin()+start);
        data[at+8]|=2;
    }
};
} // namespace

void update_garage(const Rider& base,const Progress& before,Progress& after,const Events& book,
                   gt4r::db::SpecDb& db,gt3r::Bytes& data,gt3r::Bytes& garage) {
    allocate(before,after,data);
    Garage writer{base,db,book,data,garage};
    for(const auto& [label,colors]:after.garage)for(const auto& [paint,b]:colors) {
        const Owned* prev=before.owns(label,paint)?&before.garage.at(label).at(paint):nullptr;
        writer.put(label,paint,b,prev && prev->place==b.place && (data[entry(b.place)+8]&1)?prev:nullptr);
    }
}
} // namespace tt::tour::ps2
