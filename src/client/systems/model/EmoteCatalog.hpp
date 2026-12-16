#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::emotes {
    enum class Id : uint8_t {
        None,
        Wave,
        AirDrums,
        AirGuitar,
        AirPiano,
        Airplane,
        Applause,
        ArmCircles,
        Astronaut,
        Awkward,
        Backstroke,
        Balance,
        Ballet,
        Beckon,
        BigHug,
        BlowKiss,
        Boogie,
        Bookworm,
        Bored,
        Bounce,
        Bow,
        Bowling,
        BoxStep,
        BrainFreeze,
        BreakLoose,
        Butterfly,
        CanCan,
        Celebrate,
        Charleston,
        Cheer,
        Chicken,
        Chill,
        ClapOverhead,
        Clockwork,
        CoffeeBreak,
        ComeAlong,
        Conductor,
        Confetti,
        Confused,
        Cower,
        CrabDance,
        CrossArms,
        Cry,
        Curtsy,
        Dab,
        DanceBreak,
        DeepBreath,
        Disco,
        Dizzy,
        DoubleWave,
        Drumroll,
        DuckWalk,
        Facepalm,
        FanDance,
        FancyFeet,
        FirstPlace,
        FishFlop,
        FistBump,
        FistPump,
        Flamingo,
        Floss,
        FlowerPower,
        FlyAway,
        Freeze,
        FunkyMarch,
        Gallop,
        GoLeft,
        GoRight,
        GolfSwing,
        Groove,
        HappyDance,
        Headbang,
        Heart,
        HeavyLifting,
        HelloThere,
        HighFive,
        HipHop,
        Hooray,
        Hopscotch,
        Hula,
        HypeTrain,
        IceSkating,
        Inchworm,
        InvisibleWall,
        JazzHands,
        Jog,
        Juggle,
        JumpRope,
        JumpingJacks,
        Karaoke,
        KickLine,
        KnockKnock,
        Laugh,
        LeanBack,
        Limbo,
        LookAround,
        Lost,
        March,
        Meditate,
        Mime,
        Moonwalk,
        No,
        Nod,
        OhNo,
        OnMyWay,
        Orchestra,
        OverHere,
        Paddle,
        Panic,
        PartyTime,
        PatBack,
        Peekaboo,
        Penguin,
        PhoneCall,
        PickMe,
        Point,
        Ponder,
        Popcorn,
        PowerPose,
        Praise,
        RainDance,
        RaiseRoof,
        Robot,
        RockOut,
        RollerDisco,
        Rowboat,
        RunningMan,
        Salsa,
        Salute,
        Scarecrow,
        ShakeIt,
        Shiver,
        Shrug,
        Shuffle,
        SideStretch,
        SillyWalk,
        Sleepy,
        SlowClap,
        SnowAngel,
        Sprinkler,
        StarJump,
        Stop,
        Surf,
        Swim,
        TPose,
        TapDance,
        ThankYou,
        Twist,
        Victory,
        Windmill,
        Yawn,
        Zombie,
        Count
    };

    struct Clip {
        Id id;
        std::string_view key;
        std::string_view packetId;
        std::string_view name;
        uint32_t ticks;
    };

    // Save slots by stable key, independent of display names and catalog order.
    inline constexpr Clip kWave{Id::Wave, "wave", "63695168-0bda-5316-9e71-eb64a405dd7d", "Wave", 36};
    extern const std::array<Clip, static_cast<size_t>(Id::Count) - 1> kCatalog;
    using Slots = std::array<Id, 8>;

    const Clip* Find(Id id);
    const Clip* FindPacket(std::string_view packetId);

    inline Slots LoadSlots(const std::vector<std::string>& keys) {
        Slots slots{};
        for (std::size_t i = 0; i < std::min(slots.size(), keys.size()); ++i) {
            if (keys[i].empty())
                continue;
            const auto it = std::ranges::find(kCatalog, keys[i], &Clip::key);
            if (it != kCatalog.end() && std::ranges::find(slots, it->id) == slots.end())
                slots[i] = it->id;
        }
        return slots;
    }

    inline std::vector<std::string> SaveSlots(const Slots& slots) {
        std::vector<std::string> keys(slots.size());
        for (std::size_t i = 0; i < slots.size(); ++i)
            if (const auto* clip = Find(slots[i]))
                keys[i] = clip->key;
        return keys;
    }
}
