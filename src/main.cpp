#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

using namespace geode::prelude;

namespace {
    float g_dt = 0.f;
    bool g_half = false;
    bool g_last = false;
}

class $modify(GJBaseGameLayer) {
    // queueButton can't be hooked, so read the queue just before the game processes it.
    void processQueuedButtons(float dt, bool clearInputQueue) {
        for (auto const& command : m_queuedButtons) {
            log::info("QUEUED tick={} time={:.6f} dt={:.6f} button={} push={} p2={} step={} stamp={:.6f}",
                m_gameState.m_currentProgress, m_gameState.m_levelTime, dt,
                static_cast<int>(command.m_button), command.m_isPush, command.m_isPlayer2,
                command.m_step, command.m_timestamp);
        }
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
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
