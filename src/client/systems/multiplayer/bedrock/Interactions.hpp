#pragma once
#include <cstdint>

namespace perlin {
    class GameSession;
}

namespace perlin::bedrock {
    class Interactions {
    public:
        explicit Interactions(GameSession& game);
        bool PredictPlaceState(int x, int y, int z, int32_t runtimeId, bool resolved);
        void ConfirmPlace(int x, int y, int z, int32_t runtimeId);
        void ExpirePredictions();
        void NoteUnknownBlock(int32_t networkId);
        bool SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3], const float eye[3],
                                int use, const int dest[3], bool repeat);
        bool SendUseItemInAir(const float eye[3], bool held);
        bool SendReleaseItem(const float eye[3]);
        bool SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool SendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]);
        bool SendLeaveVehicle();
        bool SendPickBlock(int bx, int by, int bz);
        bool SendCreditsFinished();
        bool SendPickEntity(uint64_t runtimeId);
        bool SendDropSelected(int count);

    private:
        GameSession& game;
    };
}
