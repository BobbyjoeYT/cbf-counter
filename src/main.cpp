// The split-step code is adapted from Click Between Frames by theyareonit (MIT licence).
#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

using namespace geode::prelude;

namespace {

struct Input {
    int tick;
    double frac;          // how far into the tick, 0 to 1
    bool down;
    int button;
    bool p1;
    double window = -1.0; // -1 = not rated yet
    double pos() const { return tick + frac; }
};

enum class Mode { Idle, Recording, Analyzing };

struct State {
    Mode mode = Mode::Idle;
    std::vector<Input> macro;
    int levelID = 0;
    std::string levelName;
    int endTick = 0;
    int tick = 0;
    bool injecting = false;

    // recording: player 1 movement so far in this tick
    float moved = 0.f;
    size_t unfinished = 0; // inputs whose frac is still a raw delta
    std::unordered_map<CheckpointObject*, std::pair<int, size_t>> checkpoints;

    // analysis: how far each side of an input can move
    int index = -1;       // -1 = check that the unchanged replay works
    int side = -1;
    double good = 0.0, bad = -1.0, offset = 0.0, early = 0.0;
    std::vector<Input> run;
    size_t next = 0;
    bool finished = false, passed = false;
    bool cbfWasOff = false;

    // replay: split steps
    bool mid = false, p1Split = false, p2Split = false, p2Done = false;
    float rotationDelta = 0.f;
    CCPoint p1Pos, p2Pos;
} s;

double maxWindow() { return static_cast<double>(Mod::get()->getSettingValue<int64_t>("max-window")); }
int surviveTicks() { return static_cast<int>(Mod::get()->getSettingValue<int64_t>("survive-ticks")); }
float analysisSpeed() { return static_cast<float>(Mod::get()->getSettingValue<int64_t>("speed")); }

Mod* cbf() { return Loader::get()->getLoadedMod("syzzi.click_between_frames"); }

// CBF is switched off while testing, because this mod does the splitting itself.
void setCbfOff(bool off) {
    if (auto mod = cbf()) mod->setSettingValue<bool>("soft-toggle", off);
    if (auto pl = PlayLayer::get()) {
        pl->m_clickBetweenSteps = false;
        pl->m_clickOnSteps = false;
    }
}

bool sameLevel(PlayLayer* pl) {
    return pl->m_level->m_levelID.value() == s.levelID
        && std::string(pl->m_level->m_levelName) == s.levelName;
}

void finishRecordedTick() {
    for (size_t i = s.unfinished; i < s.macro.size(); i++) {
        double raw = s.macro[i].frac;
        s.macro[i].frac = s.moved > 0.f ? std::clamp(raw / s.moved, 0.0, 0.999) : 0.0;
    }
    s.unfinished = s.macro.size();
    s.moved = 0.f;
}

void stopRecording() {
    finishRecordedTick();
    s.mode = Mode::Idle;
    s.endTick = s.tick;
}

void startAnalysis() {
    auto mod = cbf();
    s.cbfWasOff = mod && mod->getSettingValue<bool>("soft-toggle");
    setCbfOff(true);
    s.mode = Mode::Analyzing;
}

void stopAnalysis() {
    if (s.mode != Mode::Analyzing) return;
    s.mode = Mode::Idle;
    s.p1Split = s.p2Split = s.p2Done = false;
    CCDirector::get()->getScheduler()->setTimeScale(1.f);
    setCbfOff(s.cbfWasOff);
}

// How far input i can move before it would cross another input of the same button.
double room(int i, int side) {
    auto const& me = s.macro[i];
    double limit = side < 0 ? me.pos() : maxWindow();
    for (int j = i + side; j >= 0 && j < static_cast<int>(s.macro.size()); j += side) {
        auto const& other = s.macro[j];
        if (other.button != me.button || other.p1 != me.p1) continue;
        limit = std::min(limit, std::abs(other.pos() - me.pos()) - 0.01);
        break;
    }
    return std::max(0.0, limit);
}

void prepareRun() {
    s.run = s.macro;
    if (s.index >= 0) {
        auto& in = s.run[s.index];
        double pos = std::max(0.0, in.pos() + s.side * s.offset);
        in.tick = static_cast<int>(std::floor(pos));
        in.frac = pos - in.tick;
        std::stable_sort(s.run.begin(), s.run.end(),
            [](Input const& a, Input const& b) { return a.pos() < b.pos(); });
    }
    s.finished = false;
    s.passed = false;
}

void finishTest(bool passed) {
    if (s.finished) return;
    s.finished = true;
    s.passed = passed;
}

void startSide(int side) {
    s.side = side;
    s.good = 0.0;
    s.bad = -1.0;
    s.offset = std::min(1.0, room(s.index, side));
}

// Pick the next replay to try. Returns false when everything is rated.
bool advance() {
    if (s.index == -1) {
        s.index = 0;
        if (s.macro.empty()) return false;
        startSide(-1);
    } else {
        if (s.passed) s.good = s.offset; else s.bad = s.offset;
    }

    while (s.index < static_cast<int>(s.macro.size())) {
        double limit = room(s.index, s.side);
        bool done;
        if (s.bad < 0.0) { // still stepping outwards a tick at a time
            done = s.good >= limit || s.good >= maxWindow();
            if (!done) s.offset = std::min(s.good + 1.0, limit);
        } else {           // halve the gap until it is small
            done = s.bad - s.good <= 0.05;
            if (!done) s.offset = (s.good + s.bad) / 2.0;
        }
        if (!done) return true;

        if (s.side < 0) {
            s.early = s.good;
            startSide(1);
            s.offset = 0.0;
            continue;
        }
        s.macro[s.index].window = std::min(maxWindow(), s.early + s.good);
        s.index++;
        if (s.index < static_cast<int>(s.macro.size())) {
            startSide(-1);
            s.offset = 0.0;
        }
    }
    return false;
}

// A release that works at any nearby time (a normal cube jump) isn't a real input.
bool matters(Input const& in) {
    return in.down || in.window < maxWindow() - 0.05;
}

std::string rating(double window) {
    if (window >= maxWindow() - 0.05) return fmt::format("{:.0f}f+", maxWindow());
    return fmt::format("{:.1f}f", window);
}

ccColor3B colorFor(double window) {
    if (window < 1.5) return {255, 60, 60};
    if (window < 3.5) return {255, 150, 40};
    if (window < 6.5) return {255, 230, 60};
    return {90, 255, 90};
}

void showResults() {
    std::vector<int> order;
    for (int i = 0; i < static_cast<int>(s.macro.size()); i++) {
        if (matters(s.macro[i])) order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(),
        [](int a, int b) { return s.macro[a].window < s.macro[b].window; });

    std::string text = "Hardest inputs:\n";
    for (size_t n = 0; n < order.size() && n < 8; n++) {
        auto const& in = s.macro[order[n]];
        text += fmt::format("#{} {} at {:.2f}s: {}\n",
            order[n] + 1, in.down ? "click" : "release", in.pos() / 240.0, rating(in.window));
    }
    FLAlertLayer::create("CBF Rater", text, "OK")->show();
}

void popRating(PlayLayer* pl, Input const& in) {
    auto player = in.p1 ? pl->m_player1 : pl->m_player2;
    if (!player || !pl->m_objectLayer) return;

    auto label = CCLabelBMFont::create(rating(in.window).c_str(), "bigFont.fnt");
    label->setColor(colorFor(in.window));
    label->setScale(in.down ? 0.5f : 0.35f);
    label->setPosition(player->getPosition() + ccp(0.f, in.down ? 30.f : -30.f));
    pl->m_objectLayer->addChild(label, 1000);
    label->runAction(CCSequence::create(
        CCDelayTime::create(1.f), CCFadeOut::create(0.5f), CCRemoveSelf::create(), nullptr));
}

void clearCollisions(PlayerObject* p) {
    p->m_collisionLogTop->removeAllObjects();
    p->m_collisionLogBottom->removeAllObjects();
    p->m_collisionLogLeft->removeAllObjects();
    p->m_collisionLogRight->removeAllObjects();
    p->m_lastCollisionLeft = -1;
    p->m_lastCollisionRight = -1;
    p->m_lastCollisionBottom = -1;
    p->m_lastCollisionTop = -1;
}

void inject(PlayLayer* pl, Input const& in) {
    s.injecting = true;
    pl->handleButton(in.down, in.button, in.p1);
    s.injecting = false;
}

} // namespace

class $modify(RaterPlayer, PlayerObject) {
    static void onModify(auto& self) {
        // Run after CBF's hooks, so while recording we see each piece of a tick.
        if (!self.setHookPriorityPre("PlayerObject::update", Priority::VeryLate)
            || !self.setHookPriorityPre("PlayerObject::updateRotation", Priority::VeryLate)) {
            log::warn("Could not set player hook priority");
        }
    }

    // One piece of a split tick, the same way CBF does it.
    void piece(PlayLayer* pl, PlayerObject* p, float fullDelta, float delta, bool last,
               bool first, bool startedOnGround) {
        static_cast<RaterPlayer*>(p)->PlayerObject::update(delta);
        if (last) return;
        if (first && ((p->m_yVelocity < 0) ^ p->m_isUpsideDown)) p->m_isOnGround = startedOnGround;
        if (!p->m_isOnSlope || p->m_isDart) pl->checkCollisions(p, 0.0f, true);
        else pl->checkCollisions(p, fullDelta, true);
        p->updateRotation(delta);
        clearCollisions(p);
    }

    void update(float delta) {
        auto pl = PlayLayer::get();
        bool isP1 = pl && pl->m_player1 == this;
        bool isP2 = pl && pl->m_player2 == this;

        if (s.mode == Mode::Recording && isP1) s.moved += delta;

        if (s.mode != Mode::Analyzing || s.mid || (!isP1 && !isP2)) {
            PlayerObject::update(delta);
            return;
        }
        if (isP2) {
            if (!s.p2Done) PlayerObject::update(delta);
            return;
        }

        s.p1Split = s.p2Split = s.p2Done = false;
        std::vector<Input> due;
        while (!s.finished && s.next < s.run.size() && s.run[s.next].tick <= s.tick) {
            due.push_back(s.run[s.next++]);
        }
        if (due.empty()) {
            PlayerObject::update(delta);
            return;
        }

        bool click = false, release = false;
        for (auto const& in : due) {
            if (in.down) click = true; else release = true;
        }

        PlayerObject* p1 = this;
        PlayerObject* p2 = pl->m_player2;
        bool isDual = pl->m_gameState.m_isDualMode;
        bool ground1 = p1->m_isOnGround;
        bool ground2 = p2->m_isOnGround;
        s.p1Pos = p1->getPosition();
        s.p2Pos = p2->getPosition();

        bool split1 = ground1 || p1->m_isDashing
            || (p1->m_isDart || p1->m_isBird || p1->m_isShip || p1->m_isSwing)
            || (p1->m_isRobot && release)
            || (p1->m_touchingRings->count() && click)
            || (isDual && p2->m_touchingRings->count() && click);
        bool split2 = isDual && (ground2 || p2->m_isDashing
            || (p2->m_isDart || p2->m_isBird || p2->m_isShip || p2->m_isSwing)
            || (p2->m_isRobot && release)
            || (p2->m_touchingRings->count() && click)
            || (p1->m_touchingRings->count() && click));

        s.mid = true;
        double elapsed = 0.0;
        bool first = true;
        for (size_t i = 0; i <= due.size(); i++) {
            bool last = i == due.size();
            double end = last ? 1.0 : std::clamp(due[i].frac, elapsed, 1.0);
            float part = static_cast<float>(delta * std::max(1e-6, end - elapsed));
            s.rotationDelta = part;

            if (split1) piece(pl, p1, delta, part, last, first, ground1);
            else if (last) PlayerObject::update(delta);
            if (split2) piece(pl, p2, delta, part, last, first, ground2);
            else if (last) static_cast<RaterPlayer*>(p2)->PlayerObject::update(delta);

            if (!last) inject(pl, due[i]);
            elapsed = end;
            first = false;
        }
        s.mid = false;
        s.p1Split = split1;
        s.p2Split = split2;
        s.p2Done = true;
    }

    void updateRotation(float t) {
        auto pl = PlayLayer::get();
        if (pl && !s.mid && s.p1Split && pl->m_player1 == this) {
            PlayerObject::updateRotation(s.rotationDelta);
            this->m_lastPosition = s.p1Pos;
        } else if (pl && !s.mid && s.p2Split && pl->m_player2 == this) {
            PlayerObject::updateRotation(s.rotationDelta);
            this->m_lastPosition = s.p2Pos;
        } else {
            PlayerObject::updateRotation(t);
        }
    }
};

class $modify(RaterGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        auto pl = PlayLayer::get();
        if (pl && static_cast<GJBaseGameLayer*>(pl) == this) {
            // Ignore the real keyboard and mouse while testing.
            if (s.mode == Mode::Analyzing && !s.injecting) return;
            if (s.mode == Mode::Recording) {
                s.macro.push_back({s.tick, s.moved, down, button, isPlayer1});
            }
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto pl = PlayLayer::get();
        if (!pl || static_cast<GJBaseGameLayer*>(pl) != this || isHalfTick) {
            GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
            return;
        }

        if (s.mode == Mode::Recording) finishRecordedTick();

        if (s.mode == Mode::Analyzing && !s.finished) {
            int target = s.endTick;
            if (s.index >= 0) {
                double moved = s.macro[s.index].pos() + std::max(0.0, s.side * s.offset);
                target = std::min(s.endTick, static_cast<int>(moved) + surviveTicks());
            }
            if (s.tick >= target) finishTest(true);
        }

        s.tick++;
        if (s.mode == Mode::Idle && sameLevel(pl)) {
            for (auto const& in : s.macro) {
                if (in.tick == s.tick && in.window >= 0.0 && matters(in)) popRating(pl, in);
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(RaterPlayLayer, PlayLayer) {
    struct Fields {
        CCLabelBMFont* status = nullptr;
    };

    void resetLevel() {
        bool analyzing = s.mode == Mode::Analyzing;
        if (analyzing) s.injecting = true;
        PlayLayer::resetLevel();
        if (analyzing) {
            this->handleButton(false, 1, true);
            this->handleButton(false, 1, false);
            s.injecting = false;
        }
        s.tick = 0;
        s.next = 0;
        s.moved = 0.f;
        s.p1Split = s.p2Split = s.p2Done = false;
        if (s.mode == Mode::Recording) rewindRecording();
    }

    // After a death: go back to the last checkpoint, or start over if there is none.
    void rewindRecording() {
        CheckpointObject* last = nullptr;
        if (m_isPracticeMode && m_checkpointArray && m_checkpointArray->count() > 0) {
            last = static_cast<CheckpointObject*>(m_checkpointArray->lastObject());
        }
        auto found = s.checkpoints.find(last);
        if (!last || found == s.checkpoints.end()) {
            s.macro.clear();
            s.unfinished = 0;
            return;
        }
        s.tick = found->second.first;
        s.macro.resize(std::min(found->second.second, s.macro.size()));
        for (int button = 1; button <= 3; button++) {
            for (bool p1 : {true, false}) {
                for (auto it = s.macro.rbegin(); it != s.macro.rend(); ++it) {
                    if (it->button != button || it->p1 != p1) continue;
                    if (it->down) s.macro.push_back({s.tick, 0.0, false, button, p1});
                    break;
                }
            }
        }
        s.unfinished = s.macro.size();
    }

    void storeCheckpoint(CheckpointObject* checkpoint) {
        PlayLayer::storeCheckpoint(checkpoint);
        if (s.mode == Mode::Recording) s.checkpoints[checkpoint] = {s.tick, s.macro.size()};
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        if (object != m_anticheatSpike && s.mode == Mode::Analyzing) finishTest(false);
    }

    void levelComplete() {
        if (s.mode == Mode::Analyzing) {
            finishTest(true); // never submit a replayed completion
            return;
        }
        if (s.mode == Mode::Recording) stopRecording();
        PlayLayer::levelComplete();
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        if (s.mode != Mode::Analyzing) {
            if (m_fields->status) m_fields->status->setVisible(false);
            return;
        }

        if (!m_fields->status) {
            auto label = CCLabelBMFont::create("", "bigFont.fnt");
            label->setScale(0.35f);
            auto size = CCDirector::get()->getWinSize();
            label->setPosition({size.width / 2.f, size.height - 20.f});
            this->addChild(label, 10000);
            m_fields->status = label;
        }
        m_fields->status->setVisible(true);
        m_fields->status->setString(fmt::format("Testing input {} / {}",
            std::max(s.index + 1, 0), s.macro.size()).c_str());

        if (!s.finished) return;

        if (s.index == -1 && !s.passed) {
            stopAnalysis();
            FLAlertLayer::create("CBF Rater",
                fmt::format("The replay died at {:.2f}s, so it is out of sync. Send Claude this time and the game mode there.",
                    s.tick / 240.0),
                "OK")->show();
            this->resetLevel();
            return;
        }

        if (!advance()) {
            stopAnalysis();
            this->resetLevel();
            showResults();
            return;
        }

        prepareRun();
        this->resetLevel();
    }

    void onQuit() {
        stopAnalysis();
        if (s.mode == Mode::Recording) {
            s.mode = Mode::Idle;
            s.macro.clear();
            s.unfinished = 0;
        }
        PlayLayer::onQuit();
    }
};

class $modify(RaterPauseLayer, PauseLayer) {
    void addButton(CCMenu* menu, char const* text, float y, cocos2d::SEL_MenuHandler handler) {
        auto button = CCMenuItemSpriteExtra::create(ButtonSprite::create(text), this, handler);
        button->setScale(0.6f);
        button->m_baseScale = 0.6f;
        button->setPosition({0.f, y});
        menu->addChild(button);
    }

    void customSetup() {
        PauseLayer::customSetup();
        auto menu = CCMenu::create();
        auto size = CCDirector::get()->getWinSize();
        menu->setPosition({60.f, size.height - 40.f});
        this->addChild(menu, 100);
        addButton(menu, s.mode == Mode::Recording ? "Stop Rec" : "Record", 0.f,
            menu_selector(RaterPauseLayer::onRecord));
        addButton(menu, s.mode == Mode::Analyzing ? "Cancel" : "Analyze", -32.f,
            menu_selector(RaterPauseLayer::onAnalyze));
    }

    void onRecord(CCObject*) {
        auto pl = PlayLayer::get();
        if (!pl || s.mode == Mode::Analyzing) return;

        if (s.mode == Mode::Recording) {
            stopRecording();
            this->onResume(nullptr);
            return;
        }

        s.levelID = pl->m_level->m_levelID.value();
        s.levelName = std::string(pl->m_level->m_levelName);
        s.macro.clear();
        s.unfinished = 0;
        s.checkpoints.clear();
        this->onResume(nullptr);
        if (pl->m_isPracticeMode) pl->removeAllCheckpoints();
        pl->resetLevel();
        s.mode = Mode::Recording;
    }

    void onAnalyze(CCObject*) {
        auto pl = PlayLayer::get();
        if (!pl) return;

        if (s.mode == Mode::Analyzing) {
            stopAnalysis();
            this->onResume(nullptr);
            pl->resetLevel();
            return;
        }

        if (s.mode == Mode::Recording) stopRecording();

        if (s.macro.empty() || !sameLevel(pl)) {
            FLAlertLayer::create("CBF Rater", "Record a run on this level first.", "OK")->show();
            return;
        }

        for (auto& in : s.macro) in.window = -1.0;
        s.index = -1;
        s.offset = 0.0;
        this->onResume(nullptr);
        if (pl->m_isPracticeMode) pl->togglePracticeMode(false);
        startAnalysis();
        prepareRun();
        pl->resetLevel();
        CCDirector::get()->getScheduler()->setTimeScale(analysisSpeed());
    }
};
