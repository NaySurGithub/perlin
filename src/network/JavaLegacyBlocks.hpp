#pragma once
#include <array>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
namespace perlin::java {
    // Legacy numeric registry. Translate into the shared renderer's modern block names.
    inline std::string LegacyBlock(uint16_t state) {
        static constexpr std::string_view names[]={
            "air","stone","grass_block","dirt","cobblestone","oak_planks","oak_sapling","bedrock",
            "flowing_water","water","flowing_lava","lava","sand","gravel","gold_ore","iron_ore",
            "coal_ore","oak_log","oak_leaves","sponge","glass","lapis_ore","lapis_block","dispenser",
            "sandstone","noteblock","bed","golden_rail","detector_rail","sticky_piston","web","short_grass",
            "deadbush","piston","piston_arm_collision","white_wool","air","dandelion","poppy","brown_mushroom",
            "red_mushroom","gold_block","iron_block","double_stone_block_slab","stone_block_slab","bricks","tnt","bookshelf",
            "mossy_cobblestone","obsidian","torch","fire","mob_spawner","oak_stairs","chest","redstone_wire",
            "diamond_ore","diamond_block","crafting_table","wheat","farmland","furnace","lit_furnace","standing_sign",
            "wooden_door","ladder","rail","stone_stairs","wall_sign","lever","stone_pressure_plate","iron_door",
            "wooden_pressure_plate","redstone_ore","lit_redstone_ore","unlit_redstone_torch","redstone_torch","stone_button","snow_layer","ice",
            "snow","cactus","clay","reeds","jukebox","oak_fence","pumpkin","netherrack",
            "soul_sand","glowstone","portal","lit_pumpkin","cake","unpowered_repeater","powered_repeater","white_stained_glass",
            "trapdoor","monster_egg","stone_bricks","brown_mushroom_block","red_mushroom_block","iron_bars","glass_pane","melon_block",
            "pumpkin_stem","melon_stem","vine","fence_gate","brick_stairs","stone_brick_stairs","mycelium","waterlily",
            "nether_brick","nether_brick_fence","nether_brick_stairs","nether_wart","enchanting_table","brewing_stand","cauldron","end_portal",
            "end_portal_frame","end_stone","dragon_egg","redstone_lamp","lit_redstone_lamp","double_wooden_slab","wooden_slab","cocoa",
            "sandstone_stairs","emerald_ore","ender_chest","tripwire_hook","tripwire","emerald_block","spruce_stairs","birch_stairs",
            "jungle_stairs","command_block","beacon","cobblestone_wall","flower_pot","carrots","potatoes","wooden_button",
            "skull","anvil","trapped_chest","light_weighted_pressure_plate","heavy_weighted_pressure_plate","unpowered_comparator","powered_comparator","daylight_detector",
            "redstone_block","quartz_ore","hopper","quartz_block","quartz_stairs","activator_rail","dropper","white_terracotta",
            "white_stained_glass_pane","acacia_leaves","acacia_log","acacia_stairs","dark_oak_stairs","slime","barrier","iron_trapdoor",
            "prismarine","sea_lantern","hay_block","white_carpet","hardened_clay","coal_block","packed_ice","sunflower",
            "standing_banner","wall_banner","daylight_detector_inverted","red_sandstone","red_sandstone_stairs","double_stone_block_slab2","stone_block_slab2","spruce_fence_gate",
            "birch_fence_gate","jungle_fence_gate","dark_oak_fence_gate","acacia_fence_gate","spruce_fence","birch_fence","jungle_fence","dark_oak_fence",
            "acacia_fence","spruce_door","birch_door","jungle_door","acacia_door","dark_oak_door"
        };
        const unsigned id=state>>4,meta=state&15;
        if(id>=std::size(names))return "minecraft:stone";
        std::string n(names[id]);
        static constexpr std::string_view wood[]={"oak","spruce","birch","jungle","acacia","dark_oak"};
        static constexpr std::string_view colors[]={"white","orange","magenta","light_blue","yellow","lime","pink","gray","light_gray","cyan","purple","blue","brown","green","red","black"};
        if(id==1){static constexpr std::string_view v[]={"stone","granite","polished_granite","diorite","polished_diorite","andesite","polished_andesite"};if(meta<std::size(v))n=v[meta];}
        if(id==3){if(meta==1)n="coarse_dirt";else if(meta==2)n="podzol";}
        if(id==5||id==6){unsigned i=meta&7;if(i<std::size(wood))n=std::string(wood[i])+(id==5?"_planks":"_sapling");}
        if(id==17||id==18||id==161||id==162){unsigned i=(meta&3)+(id>=161?4:0);if(i<std::size(wood))n=std::string(wood[i])+((id==17||id==162)?"_log":"_leaves");}
        if(id==12&&meta==1)n="red_sand";
        if(id==35||id==95||id==159||id==160||id==171)n=std::string(colors[meta])+(id==35?"_wool":id==95?"_stained_glass":id==159?"_terracotta":id==160?"_stained_glass_pane":"_carpet");
        if(id==98){static constexpr std::string_view v[]={"stone_bricks","mossy_stone_bricks","cracked_stone_bricks","chiseled_stone_bricks"};if(meta<4)n=v[meta];}
        if(id==43||id==44){static constexpr std::string_view v[]={"smooth_stone_slab","sandstone_slab","petrified_oak_slab","cobblestone_slab","brick_slab","stone_brick_slab","nether_brick_slab","quartz_slab"};n=v[meta&7];if(id==43)n="double_"+n;}
        if(id==125||id==126){n=std::string(wood[(meta&7)<6?(meta&7):0])+"_slab";if(id==125)n="double_"+n;}
        if(id==181||id==182)n=id==181?"double_red_sandstone_slab":"red_sandstone_slab";
        if(id==31)n=meta==2?"fern":meta==1?"short_grass":"deadbush";
        if(id==38){static constexpr std::string_view flowers[]={"poppy","blue_orchid","allium","azure_bluet","red_tulip","orange_tulip","white_tulip","pink_tulip","oxeye_daisy"};if(meta<9)n=flowers[meta];}
        if(id==24||id==179){if(meta==1)n="chiseled_"+n;else if(meta==2)n="cut_"+n;}
        if(id==168)n=meta==1?"prismarine_bricks":meta==2?"dark_prismarine":"prismarine";
        return "minecraft:"+n;
    }
    using Properties=std::vector<std::pair<std::string,std::string>>;
    inline Properties LegacyProperties(uint16_t state) {
        const int id=state>>4,m=state&15;
        Properties p;
        auto number=[&](const char* key,int value){p.emplace_back(key,std::to_string(value));};
        auto text=[&](const char* key,const char* value){p.emplace_back(key,value);};
        if(id==17||id==162||id==170){text("pillar_axis",(m&12)==4?"x":(m&12)==8?"z":"y");}
        if(id==6)number("age_bit",(m>>3)&1);
        if(id==18||id==161)number("persistent_bit",(m>>2)&1);
        if(id>=8&&id<=11)number("liquid_depth",m);
        switch(id){case 53:case 67:case 108:case 109:case 114:case 128:case 134:case 135:case 136:case 156:case 163:case 164:case 180:
            number("weirdo_direction",m&3);number("upside_down_bit",(m>>2)&1);break;
        case 44:case 126:case 182:number("top_slot_bit",(m>>3)&1);text("vertical_half",(m&8)?"top":"bottom");break;
        case 23:case 54:case 61:case 62:case 65:case 68:case 130:case 146:case 158:
            number("facing_direction",m&7);if((m&7)>=2&&(m&7)<=5){static constexpr const char* d[]={"north","south","west","east"};text("cardinal_direction",d[(m&7)-2]);}break;
        case 50:case 75:case 76:{static constexpr const char* d[]={"unknown","east","west","south","north","top"};if(m<6)text("torch_facing_direction",d[m]);break;}
        case 63:case 176:number("ground_sign_direction",m);break;
        case 177:number("facing_direction",m&7);break;
        case 78:number("height",m&7);number("layers",(m&7)+1);break;
        case 59:case 104:case 105:case 141:case 142:number("growth",m&7);break;
        case 60:number("moisturized_amount",m&7);break;
        case 55:number("redstone_signal",m);break;
        case 70:case 72:number("redstone_signal",m?15:0);break;
        case 147:case 148:number("redstone_signal",m);break;
        case 64:case 71:case 193:case 194:case 195:case 196:case 197:
            number("upper_block_bit",(m>>3)&1);if(m&8)number("door_hinge_bit",m&1);else {number("direction",m&3);number("open_bit",(m>>2)&1);}break;
        case 96:case 167:number("direction",m&3);number("open_bit",(m>>2)&1);number("upside_down_bit",(m>>3)&1);break;
        case 107:case 183:case 184:case 185:case 186:case 187:number("direction",m&3);number("open_bit",(m>>2)&1);break;
        default:break;}
        return p;
    }
}
