// TT pages for GT4R's SaveEditorScreen. All changes stay on the working
// copy until Save. Use database labels for identity and translated names
// for display. An owned motorcycle is identified by both label and paint.
using Label = std::string;
using Items = std::vector<ChoicePopup::Item>;

static Label license_name(int level) {
    static const char* names[]{"None","Novice","Junior","Expert","Super"};
    return names[level];
}
static Label medal_name(int medal) {
    static const char* names[]{"No medal","Bronze","Silver","Gold"};
    return names[medal];
}
Label bike_name(const Label& label) const {
    if(label.empty())return "None";
    auto& bike=catalog_->bikes.at(catalog_->bike(label));
    return bike.name.empty()?label:bike.name;
}
void ask(Label question,Label action,std::function<void()> apply) {
    confirm_.open(std::move(question),{{std::move(action),[this,apply=std::move(apply)] {
        apply();
        changed();
    }},{"Cancel",[]{}}});
}
void build_career() {
    auto& p=state();
    heading("Rider");
    link("Name",p.name,"",[this] {
        text_.open("Rider name",state().name,20,[this](const Label& name) {
            if(name==state().name)return;
            if(name.empty() || name.front()==' ' || name.back()==' ')return fail("Use a name without leading or trailing spaces.");
            state().name=name;
            changed();
        });
    }).cross_hint="rename";
    number("Height",p.height,160,190,1,[this](s64 cm){document_->height(int(cm));},
           "Applies to all four riding forms.",[](s64 cm){return std::to_string(cm)+" cm";});
    choice("Riding form",{"A","B","C","D"},p.style,[this](int i) {
        state().style=i;
        state().gear.form=state().forms.at(i);
    },"Select a saved form. Use Riding Form in TT Mode to change the pose.");
    choice("Outfit",{"1","2","3","4"},p.fitting,[this](int i) {
        auto& rider=state();
        rider.outfits.at(rider.fitting)=rider.gear;
        rider.fitting=i;
        rider.gear=rider.outfits.at(i);
        rider.gear.height=rider.height;
        rider.gear.form=rider.forms.at(rider.style);
    },"Switch between your saved riding outfits.");
    heading("Tourist Trophy Mode");
    number("Day",s64(p.days)+1,1,100000000,1,[this](s64 day) {
        state().days=u32(day-1);
        if(day==1)state().last_day={};
    },"Move the calendar without adding a race.",[](s64 v){return std::to_string(v)+"   "+date_text(int(v)-1);});
    info("Current license",license_name(p.license()));
    info("Events cleared",with_commas(p.cleared(events())));
    if(!p.cup.series.empty()) {
        link("Current series",events().cup(p.cup.series).title,
             "Check the next round and each rider's points in grid order.",[this] {
            push(events().cup(state().cup.series).title,[this] {
                const auto& field=state().cup;
                const auto& series=events().cup(field.series);
                const auto& race=events().event(series.rounds.at(field.round));
                info("Round "+std::to_string(field.round+1)+" of "+std::to_string(series.rounds.size()),
                     course_name(race.data.course));
                heading("Championship points");
                for(size_t i=0;i<field.riders.size();++i) {
                    const auto name=i?"Rival "+std::to_string(i):"You";
                    info(name+"   "+bike_name(field.riders[i]),
                         "Color "+std::to_string(field.paints.at(i)+1)+"     "+
                         std::to_string(field.points.at(i))+" pts");
                }
                link("Back to Career","","Return without changing this championship.",[this]{back();});
            });
        }).cross_hint="standings";
        link("Retire from series","","Abandon the saved grid and points. Keep previously recorded finishes.",[this] {
            ask("Retire from this championship?","Retire",[this]{state().cup={};});
        });
    }
    choice("Ending movie",{"Locked","Available"},p.ending,[this](int i){state().ending=i!=0;});
    heading("Rider files");
    link("Save as a new rider","","Write a separate slot now. Keep the current career selected.",[this]{save(true);}).cross_hint="save copy";
    if(card_image_)link("Save a PS2 copy",events().release.name,"Keep the original card, other saves and native riders unchanged.",[this] {
        confirm_.open("Save the "+events().release.zone+" rider to a new PS2 card copy in exports?",{{"Create copy",[this] {
            try {
                const auto dir=(std::filesystem::path(app_.data_dir())/"exports").string();
                const auto name=tt::tour::ps2::save_copy(*card_image_,state(),events(),*app_.db(),dir);
                exported_=true;
                done("Saved exports/"+name+". The original card is unchanged.");
                if(tt::game::trace_ui())LOG_INFO("TT editor exported PS2 %s",name.c_str());
            } catch(const std::exception& error) {fail(error.what());}
        }},{"Cancel",[]{}}});
    }).cross_hint="save copy";
    if(!document_->slot().empty())info("Editing",document_->slot());
}

void pick_paint(const Label& label) {
    const auto& bike=events().bikes.at(label);
    Items paints;
    for(int i=0;i<bike.paints;++i) {
        ChoicePopup::Item row;
        row.label="Color "+std::to_string(i+1);
        row.note=state().owns(label,i)?"Owned":"";
        row.picture=label;
        paints.push_back(std::move(row));
    }
    picker_.open(bike_name(label),std::move(paints),0,[this,label](int paint) {
        if(!state().owns(label,paint)) {
            document_->grant(label,paint);
            changed();
        }
        open_bike(label,paint);
    });
    picker_.back=[this,label]{pick_bike(label);};
}
void pick_bike(const Label& current={}) {
    Items bikes;
    int now=0;
    const auto& rows=catalog_->bikes;
    for(const auto& b:rows) {
        ChoicePopup::Item row;
        row.label=b.name;
        row.picture=b.label;
        if(state().garage.contains(b.label))row.note="Owned";
        if(current==b.label)now=int(bikes.size());
        bikes.push_back(std::move(row));
    }
    picker_.open("Choose a motorcycle",std::move(bikes),now,[this](int i) {
        const auto label=picker_.items.at(size_t(i)).picture;
        pick_paint(label);
    });
}
void sheet_page(const Label& key,int paint,int slot) {
    auto& sheet=state().garage.at(key).at(paint).setups.at(slot);
    const auto title=Label("Setup ")+char('A'+slot);
    page().car=key;
    heading(bike_name(key)+"    Color "+std::to_string(paint+1));
    using Unit=tt::tour::SheetControl::Unit;
    for(const auto& item:tt::tour::sheet_controls(*app_.db(),key,sheet)) {
        auto set=[&sheet,item](int v){sheet=item.change(v);};
        if(item.unit==Unit::Part) {
            if(item.low==item.high) {
                const bool racing=item.name=="Exhaust" && events().bikes.at(key).racing;
                info(item.name,racing?"Racing":item.labels.at(item.value));
            } else choice(item.name,item.labels,item.value,set,"");
        } else if(item.unit==Unit::Ratio) {
            number(item.name,item.value,item.low,item.high,1,set,
                   "Type the ratio in thousandths. Enter 1800 for 1.800. Changing Final preserves individual gears.",
                   [](s64 v) {
                char b[24];
                std::snprintf(b,sizeof b,"%d.%03d",int(v/1000),int(v%1000));
                return Label(b);
            });
        } else if(item.unit==Unit::Speed) {
            number("Auto speed",item.value,item.low,item.high,1,set,
                   "Enter tens of km/h. For 280 km/h enter 28. This recalculates every forward ratio using the current Final.",
                   [](s64 v){return std::to_string(v*10)+" km/h";});
        } else {
            number(item.name,item.value,item.low,item.high,1,set,
                   "Levels "+std::to_string(item.low)+" to "+std::to_string(item.high)+" on this bike.");
        }
    }
    heading("Manage "+title);
    link("Copy to another sheet","","Replace settings in the destination. Leave your active sheet selected.",[this,key,paint,slot,title] {
        Items choices;
        for(int i=0;i<3;++i)if(i!=slot)choices.push_back({Label("Setup ")+char('A'+i)});
        picker_.open("Copy "+title+" to",std::move(choices),0,[this,key,paint,slot](int i){
            const int dest=i>=slot?i+1:i;
            ask(Label("Replace the settings in Setup ")+char('A'+dest)+"?","Copy",[this,key,paint,slot,dest] {
                auto& sheets=state().garage.at(key).at(paint).setups;
                sheets[dest]=sheets[slot];
            });
        });
    });
    link("Restore stock settings","","Reset this sheet. Keep paint, number and the other two sheets.",[this,key,paint,slot,title] {
        ask("Restore stock settings for "+title+"?","Restore",[this,key,paint,slot] {
            state().garage.at(key).at(paint).setups.at(slot)={};
        });
    });
}
void open_bike(const Label& key,int paint) {
    push(bike_name(key),[this,key,paint] {
        auto& p=state();
        const bool selected=p.selected==key && p.selected_paint==paint;
        auto& b=p.garage.at(key).at(paint);
        page().car=key;
        heading(bike_name(key));
        info("Color",std::to_string(paint+1));
        if(selected)info("Current motorcycle","Yes");
        else if(!p.cup.series.empty())info("Change bike","Series in progress");
        else link("Ride this motorcycle","","Select this model and color in TT Mode.",[this,key,paint] {
            document_->select(key,paint);
            changed();
        }).cross_hint="select";
        choice("Favorite",{"No","Yes"},document_->favorite(key),[this,key](int v){document_->favorite(key,v!=0);},
               "Favorites apply to every color of a model.");
        choice("Setup sheet",{"A","B","C"},b.slot,[&b](int v){b.slot=v;},
               "Switch sheets without changing suspension, gears, brakes or tires.");
        link("Edit selected sheet",Label("Setup ")+char('A'+b.slot),
             "Change the bike's parts and setup, reset this sheet or copy it to another sheet.",[this,key,paint,slot=b.slot] {
            push(Label("Setup ")+char('A'+slot),[this,key,paint,slot]{sheet_page(key,paint,slot);});
        });
        if(events().bikes.at(key).variable_plate) {
            std::vector<Label> values{"Factory"};
            for(int i=0;i<=104;++i)values.push_back(std::to_string(i));
            choice("Race number",values,b.plate+1,[&b](int v){b.plate=v-1;},
                   "Choose Factory to restore the original race number.");
        }
        if(!selected && (p.cup.riders.empty() || p.cup.riders.front()!=key))
            link("Remove from garage","","Remove this color and all three of its setup sheets.",[this,key,paint] {
                ask("Remove this motorcycle and its settings?","Remove",[this,key,paint] {
                    document_->remove(key,paint);
                    back();
                });
            });
    });
}
void build_garage() {
    link("Add a motorcycle","","Choose a model and a paint color. An owned color opens its existing setup.",[this]{pick_bike();});
    link("Add all missing models","","Add one stock bike per missing model. Keep owned colors and settings.",[this] {
        ask("Add all missing motorcycle models?","Add models",[this]{document_->fill_garage();});
    });
    heading("Garage    "+times(state().bike_count(),"motorcycle","motorcycles"));
    for(const auto& bike:catalog_->bikes) {
        const auto it=state().garage.find(bike.label);
        if(it==state().garage.end())continue;
        for(const auto& [paint,b]:it->second) {
            const bool active=bike.label==state().selected && paint==state().selected_paint;
            auto& row=link(bike.name,active?"Current":document_->favorite(bike.label)?"Favorite":"Color "+std::to_string(paint+1),
                "Color "+std::to_string(paint+1)+"    Setup "+char('A'+b.slot),
                [this,label=bike.label,n=int(paint)]{open_bike(label,n);});
            row.car=bike.label;
        }
    }
}
Label lesson_label(int level,int n) const {
    const auto& e=events().event(events().test(level,n));
    return std::string(1," NJES"[level])+"-"+std::to_string(n)+"   "+e.name;
}
void license_page(int level) {
    auto title=license_name(level);
    heading(title+"   "+medal_name(state().class_medal(level)));
    link("Raise class medals","","Keep all higher medals. No recorded times are added.",[this,level,title] {
        picker_.open(title+" minimum medal",{{"Bronze"},{"Silver"},{"Gold"}},0,[this,level](int i){
            document_->promote(i+1,level);
            changed();
        });
    });
    for(int n=1;n<=10;++n) {
        auto key=events().test(level,n);
        const auto r=state().result(key);
        const auto& e=events().event(key);
        auto& row=choice(lesson_label(level,n),{"No medal","Bronze","Silver","Gold"},r.medal,
            [this,key](int m){document_->lesson(key,m);},
            "Personal best   "+time_text(r.best)+"\nGold   "+time_text(e.data.target_ms[0])+
            "\nSilver   "+time_text(e.data.target_ms[1])+"\nBronze   "+time_text(e.data.target_ms[2]));
        row.square=[this,key]{edit_time(key);};
        row.square_hint="{Square} time";
        if(!e.grid.empty())row.car=e.grid.front().car;
    }
}
void build_licenses() {
    heading("License School");
    link("Open all tests","","Raise the prerequisites for S-10 to bronze. Keep better medals and all recorded times.",[this] {
        confirm_.open("Make all 40 tests available?",{
            {"Open now with class gear",[this]{document_->open_school(true);changed();}},
            {"Show awards in TT Mode",[this]{document_->open_school(false);changed();}},
            {"Cancel",[]{}}
        });
    });
    link("Gold on all tests","","Set every medal to gold without adding times. TT Mode will offer class prizes.",[this] {
        ask("Give this rider all 40 gold medals?","Award gold",[this]{document_->promote(3);});
    });
    heading("Classes");
    for(int level=1;level<=4;++level) {
        int passed=0;
        for(int n=1;n<=10;++n)passed+=state().result(events().test(level,n)).medal>0;
        link(license_name(level),passed==10?medal_name(state().class_medal(level)):std::to_string(passed)+" / 10",
             "Edit individual medals and times or raise all ten medals.",[this,level] {
            push(license_name(level),[this,level]{license_page(level);});
        });
    }
}
void build_events() {
    heading("Race events");
    for(const auto& series:events().series) {
        int wins=0;
        for(const auto& key:series.rounds)wins+=state().result(key).place==1;
        link(series.title,std::to_string(wins)+" / "+std::to_string(series.rounds.size()),
            "Edit best finishes. Points and entries in a current series stay unchanged.",[this,id=series.id] {
            push(events().cup(id).title,[this,id] {
                const auto& cup=events().cup(id);
                heading(cup.title);
                auto keys=cup.rounds;
                if(!cup.championship.empty())keys.push_back(cup.championship);
                link("Win all rounds","","Set each result in this event to first place. The editor leaves prizes alone.",
                     [this,keys] {
                    ask("Set all these results to first place?","Win all",[this,keys]{
                        for(auto& key:keys)document_->race(key,1);
                    });
                });
                int n=0;
                for(const auto& key:keys) {
                    const auto& e=events().event(key);
                    const auto r=state().result(key);
                    auto label=key==cup.championship?"Championship":"Round "+std::to_string(++n)+"   "+e.name;
                    choice(label,{"No result","1st","2nd","3rd","4th"},r.place,
                        [this,key](int v){document_->race(key,v);},e.name);
                }
            });
        });
    }
}
void build_challenge() {
    link("Clear all challenges","","Record all "+std::to_string(events().challenges.size())+" wins. Use Prizes for individual awards or Garage to add bikes directly.",[this] {
        ask("Mark all challenges as won?","Mark all won",[this]{
            for(auto& key:events().challenges)document_->race(key,1);
        });
    });
    heading("Challenge Mode");
    for(auto& key:events().challenges) {
        const auto& e=events().event(key);
        const auto& label=e.grid.front().car;
        auto& row=choice(bike_name(label),{"Open","Won"},state().result(key).place==1,
            [this,key](int v){document_->race(key,v);},state().challenge==key?
            "Collect the pending prize before changing this result.":e.name);
        row.enabled=state().challenge!=key;
        row.car=label;
    }
}
void offer_color(const Label& key,const Label& bike) {
    Items choices;
    std::vector<int> paints;
    for(int i=0;i<events().bikes.at(bike).paints;++i)if(!state().owns(bike,i)) {
        ChoicePopup::Item item;
        item.label="Color "+std::to_string(i+1);
        item.picture=bike;
        paints.push_back(i);
        choices.push_back(std::move(item));
    }
    if(choices.empty())return fail("All colors are already in the garage.");
    picker_.open("Challenge prize",std::move(choices),0,[this,key,paints](int i) {
        const int paint=paints.at(size_t(i));
        ask("Offer color "+std::to_string(paint+1)+" next time in TT Mode?","Offer",[this,key,paint]{
            document_->offer(key,paint);
        });
    });
}
void build_prizes() {
    const auto offers=document_->prizes();
    if(offers.empty()) {
        heading("No prizes available");
        info("Earn a license, race prize or Challenge bike.","");
        return;
    }
    std::map<Label,Label> titles;
    for(const auto& series:events().series) {
        if(!series.championship.empty())titles[series.championship]=series.title;
        int n=0;
        for(const auto& key:series.rounds)titles[key]=series.title+"   "+std::to_string(++n);
    }
    int previous=-1;
    for(const auto& reward:offers) {
        const int group=reward.school?0:reward.challenge?1:2;
        if(previous!=group)heading(group==0?"License School":group==1?"Challenge Mode":"Race events");
        previous=group;
        const auto key=reward.key;
        Label title=reward.school?license_name(reward.school):reward.challenge?bike_name(reward.bike):titles.at(key);
        Label hint;
        if(reward.school)hint=medal_name(state().class_medal(reward.school))+"   Certificate\n";
        if(!reward.challenge && !reward.bike.empty())hint+=bike_name(reward.bike)+"\n";
        if(reward.gear)hint+="Riding gear\n";
        if(reward.ending)hint+="Ending movie\n";
        const bool busy=reward.challenge && !state().challenge.empty();
        const bool cup=!state().cup.series.empty();
        if(reward.waiting)hint+="Load this rider in TT Mode to collect.";
        else if(cup)hint+="Finish or retire from this championship first.";
        else if(busy)hint+="Collect the waiting Challenge motorcycle first.";
        else if(reward.challenge)hint+="Choose an unowned color. TT Mode offers one Challenge motorcycle at a time.";
        else if(reward.school)hint+="Show this class's earned awards again on entry to TT Mode.";
        else hint+="Offer earned prizes in TT Mode. Championship numbers require a live finish.";
        auto& row=link(title,reward.waiting?"Waiting":reward.challenge?"Choose color":"Offer",hint,
            [this,key,challenge=reward.challenge,bike=reward.bike] {
                if(challenge)return offer_color(key,bike);
                ask("Offer these prizes next time in TT Mode?","Offer",[this,key]{document_->offer(key);});
            });
        row.car=reward.bike;
        row.enabled=!reward.waiting && !busy && !cup;
        row.cross_hint=reward.challenge?"color":"offer";
    }
}

void build_gear() {
    link("Add all riding gear","","Put the disc's riding gear in the closet without changing any outfit.",[this] {
        ask("Add all riding gear to the closet?","Add gear",[this]{document_->kit();});
    });
    static const char* category[]{"","Helmets","Racing suits","Jackets","Pants","Gloves","Boots"};
    for(int type=1;type<=6;++type) {
        int count=0,owned=0;
        for(const auto& [model,item]:events().gear)if(item.kind==type) {
            ++count;
            owned+=state().closet.contains(model);
        }
        if(!count)continue;
        link(category[type],std::to_string(owned)+" / "+std::to_string(count),
             "Change what is available in Riding Gear. Items in an outfit stay in the closet.",[this,type] {
            push(category[type],[this,type] {
                heading(category[type]);
                for(const auto& [key,item]:events().gear)if(item.kind==type) {
                    const auto title=item.name.empty()?key:item.name;
                    if(document_->wearing(key))info(title,"Equipped");
                    else choice(title,{"Missing","Owned"},state().closet.contains(key),
                         [this,model=Label(key)](int v){document_->clothing(model,v!=0);},key);
                }
            });
        });
    }
}
void edit_time(const Label& key) {
    const auto& e=events().event(key);
    const auto r=state().result(key);
    pad_.open("Test time",r.best,1,e.data.target_ms[2],true,[this,key,best=r.best](s64 ms){
        if(pad_.digits.empty())return;
        // The shared number pad clamps on OK. A clamped value here
        // would grant a medal for a time the player never entered.
        const auto digits=std::stoll(pad_.digits);
        if(pad_.value()!=ms || digits/1000%100>=60)
            return fail("Enter a valid time at or below the bronze target.");
        if(ms==best)return;
        document_->license_time(key,u32(ms));
        changed();
    });
}
Label course_name(const Label& id) const {
    for(const auto& track:catalog_->tracks)if(track.label==id)return track.name;
    return id;
}
void course_page(const Label& id) {
    heading("Time Trial and Free Run");
    const auto& top=state().course_times.at(id);
    for(size_t i=0;i<top.size();++i) {
        const auto& row=top[i];
        auto& r=link(std::to_string(i+1)+"    "+bike_name(row.bike),time_text(row.ms),
                     "Remove this ranking. The remaining times move up together.",[this,id,i] {
            ask("Remove this lap time?","Remove",[this,id,i] {
                document_->remove_time(id,i);
                if(!state().course_times.contains(id))back();
            });
        });
        r.cross_hint="remove";
        r.car=row.bike;
    }
    link("Clear rankings","","Remove all saved Free Run and Time Trial times for this course.",[this,id] {
        ask("Clear this course's rankings?","Clear times",[this,id] {
            state().course_times.erase(id);
            back();
        });
    });
}
void build_records() {
    auto& p=state();
    heading("Career records");
    if(card_image_)info("Attempts and wins","Native riders only");
    else {
        number("Attempts",p.starts,p.wins,4294967295LL,1,[&p](s64 v){p.starts=u32(v);});
        number("Wins",p.wins,0,p.starts,1,[&p](s64 v){p.wins=u32(v);});
    }
    number("Prize motorcycles",p.prize_bikes,0,4294967295LL,1,[&p](s64 v){p.prize_bikes=u32(v);});
    for(int i=0;i<int(p.rank_counts.size());++i)number(i?ordinal(i-1)+" place":"Retirements",p.rank_counts[i],0,4294967295LL,1,
        [&p,i](s64 v){p.rank_counts[i]=u32(v);});
    for(bool computer:{false,true}) {
        auto& metres=computer?p.bspec_distance:p.aspec_distance;
        number(computer?"B-Spec distance":"A-Spec distance",metres,0,100000000LL*4294967295LL,1,
               [&metres](s64 v){metres=v;},"Total in meters. The motorcycle's condition is separate.",
               [](s64 v){return with_commas(v)+" m";});
    }
    heading("Course rankings");
    if(p.course_times.empty())info("Time Trial and Free Run","No recorded laps");
    for(const auto& [id,rows]:p.course_times)if(!rows.empty())
        link(course_name(id),time_text(rows.front().ms),times(int(rows.size()),"saved time","saved times"),
             [this,id=Label(id)]{push(course_name(id),[this,id]{course_page(id);});});
    heading("License School times");
    for(int level=1;level<=4;++level)for(int n=1;n<=10;++n) {
        auto key=events().test(level,n);
        auto ms=p.result(key).best;
        auto& row=link(lesson_label(level,n),time_text(ms),
            "Enter minutes, seconds and thousandths. The new time replaces the first ranking entry and can improve the medal.",
            [this,key]{edit_time(key);});
        row.cross_hint="edit time";
        if(ms || p.rankings.contains(key)) {
            row.square_hint="{Square} clear times";
            row.square=[this,key]{
                ask("Clear all times for this test and keep its medal?","Clear times",[this,key]{document_->license_time(key,0);});
            };
        }
    }
}
void build_arcade() {
    link("Unlock all motorcycles","","Make every model available in Arcade. The TT Mode garage is separate.",[this] {
        ask("Unlock every Arcade motorcycle?","Unlock",[this]{
            for(const auto& [label,b]:events().bikes)document_->arcade(label,true);
        });
    });
    heading("Arcade Mode");
    for(const auto& bike:catalog_->bikes) {
        const auto key=bike.label;
        if(events().arcade_start.contains(key))info(bike.name,"Starter");
        else choice(bike.name,{"Locked","Available"},state().arcade_unlocks.contains(key),
            [this,key](int v){document_->arcade(key,v!=0);},"Available in Arcade bike selection.").car=key;
    }
}

