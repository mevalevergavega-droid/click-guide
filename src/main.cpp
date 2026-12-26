#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;

// Tiempos en segundos, alternando: presiona, suelta, presiona, suelta...
static std::vector<double> s_recording; // lo que grabas en práctica
static std::vector<double> s_guide;     // lo que se muestra

static std::string levelKey(GJGameLevel* level) {
    int id = level->m_levelID.value();
    if (id > 0) return "guide-" + std::to_string(id);
    return "guide-local-" + std::string(level->m_levelName);
}

class ClickGuide : public CCNode {
protected:
    CCDrawNode* m_draw = nullptr;
    CCLabelBMFont* m_label = nullptr;

    static constexpr float LINE_X = 60.f;  // "ahora"
    static constexpr float SPEED = 150.f;  // píxeles por segundo
    static constexpr float AHEAD = 2.f;    // segundos de anticipación

    bool init() override {
        if (!CCNode::init()) return false;
        m_draw = CCDrawNode::create();
        this->addChild(m_draw);
        m_label = CCLabelBMFont::create("", "bigFont.fnt");
        m_label->setScale(0.5f);
        m_label->setPosition({ LINE_X, 28.f });
        this->addChild(m_label);
        this->scheduleUpdate();
        return true;
    }

    void box(float x1, float x2, float h, ccColor4F color) {
        CCPoint v[4] = { {x1, -h}, {x2, -h}, {x2, h}, {x1, h} };
        m_draw->drawPolygon(v, 4, color, 0.f, color);
    }

    void update(float) override {
        auto pl = PlayLayer::get();
        if (!pl) return;
        double now = pl->m_gameState.m_levelTime;

        m_draw->clear();
        m_label->setString("");
        if (s_guide.empty()) {
            if (pl->m_isPracticeMode) m_label->setString("GRABANDO");
            return;
        }

        this->box(LINE_X - 1.f, LINE_X + 1.f, 18.f, { 1.f, 1.f, 1.f, 0.9f });

        for (size_t i = 0; i + 1 < s_guide.size(); i += 2) {
            double start = s_guide[i] - now;
            double end = s_guide[i + 1] - now;
            if (end < 0 || start > AHEAD) continue;

            float x1 = LINE_X + static_cast<float>(std::max(start, 0.0)) * SPEED;
            float x2 = LINE_X + static_cast<float>(std::min(end, (double)AHEAD)) * SPEED;
            x2 = std::max(x2, x1 + 4.f); // que los clicks cortos se vean

            bool hold = s_guide[i + 1] - s_guide[i] > 0.15;
            bool active = start <= 0;
            ccColor4F color = active ? ccColor4F{ 0.2f, 1.f, 0.3f, 0.9f }
                            : hold   ? ccColor4F{ 1.f, 0.6f, 0.1f, 0.8f }
                                     : ccColor4F{ 0.2f, 0.7f, 1.f, 0.8f };
            this->box(x1, x2, 10.f, color);
            if (active) m_label->setString(hold ? "MANTEN" : "CLICK");
        }
    }

public:
    static ClickGuide* create() {
        auto ret = new ClickGuide();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        s_recording.clear();
        s_guide = Mod::get()->getSavedValue<std::vector<double>>(levelKey(m_level));

        if (!m_uiLayer) return;
        auto guide = ClickGuide::create();
        guide->setID("click-guide"_spr);
        guide->setPosition({ 0.f, 40.f });
        m_uiLayer->addChild(guide, 100);
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        // Al volver a un checkpoint se borra lo grabado después de él
        double now = m_gameState.m_levelTime;
        while (!s_recording.empty() && s_recording.back() >= now) s_recording.pop_back();
        if (s_recording.size() % 2 == 1) s_recording.push_back(now);
    }

    void levelComplete() {
        if (m_isPracticeMode && !s_recording.empty()) {
            if (s_recording.size() % 2 == 1) s_recording.push_back(m_gameState.m_levelTime);
            Mod::get()->setSavedValue(levelKey(m_level), s_recording);
            s_guide = s_recording;
        }
        PlayLayer::levelComplete();
    }
};

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);

        auto pl = PlayLayer::get();
        if (!pl || pl != static_cast<GJBaseGameLayer*>(this)) return;
        if (!pl->m_isPracticeMode || button != 1 || !isPlayer1) return;

        // Solo guarda si cambia el estado (presionado / suelto)
        bool holding = s_recording.size() % 2 == 1;
        if (down != holding) s_recording.push_back(m_gameState.m_levelTime);
    }
};
