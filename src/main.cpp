#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

using namespace geode::prelude;

namespace {
    float g_dt = 0.f;
    bool g_half = false;
    bool g_last = false;
}

class $modify(GJBaseGameLayer) {
    void queueButton(int button, bool push, bool isPlayer2, double timestamp) {
        log::info("QUEUE tick={} time={:.6f} button={} push={} p2={} stamp={:.6f}",
            m_gameState.m_currentProgress, m_gameState.m_levelTime,
            button, push, isPlayer2, timestamp);
        GJBaseGameLayer::queueButton(button, push, isPlayer2, timestamp);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        log::info("APPLY tick={} time={:.6f} dt={:.6f} half={} last={} button={} down={} p1={}",
            m_gameState.m_currentProgress, m_gameState.m_levelTime,
            g_dt, g_half, g_last, button, down, isPlayer1);
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        g_dt = dt;
        g_half = isHalfTick;
        g_last = isLastTick;
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};
