#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;

// Tiempos en segundos, alternando: presiona, suelta, presiona, suelta...
static std::vector<double> s_recording; // lo que grabas en práctica
static std::vector<double> s_guide;     // lo que se muestra

// Clicks adelantados que esperan su momento (Auto Input Correction)
static std::vector<std::pair<double, bool>> s_pending; // tiempo, presionado
static constexpr double TOLERANCE = 0.05; // 50 ms

// Ruta de la nave/wave grabada en práctica (tiempo y altura)
static std::vector<double> s_pathT, s_pathY;   // lo que grabas
static std::vector<double> s_routeT, s_routeY; // lo que sigue el bot
static bool s_botActive = false;
static bool s_userHolding = false; // tu dedo
static bool s_gameHolding = false; // lo que recibe el juego
static double s_lastY = 0;
static constexpr double START_ERROR = 10.0; // cuándo entra el bot (1 bloque = 30)
static constexpr double STOP_ERROR = 3.0;   // cuándo te devuelve el control

static void resetBot() {
    s_botActive = false;
    s_gameHolding = false;
}

static bool aicOn() {
    return Mod::get()->getSettingValue<bool>("aic");
}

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
        if (aicOn() && !pl->m_isPracticeMode && !s_guide.empty()) {
            this->box(150.f, 154.f, 4.f, { 1.f, 0.2f, 0.2f, 1.f }); // punto rojo: AIC ON
        }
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
        if (s_botActive) m_label->setString("BOT");
        if (aicOn() && !pl->m_isPracticeMode && std::string(m_label->getString()).empty()) {
            m_label->setString("AIC ON");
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
        s_pending.clear();
        s_guide = Mod::get()->getSavedValue<std::vector<double>>(levelKey(m_level));
        s_routeT = Mod::get()->getSavedValue<std::vector<double>>(levelKey(m_level) + "-t");
        s_routeY = Mod::get()->getSavedValue<std::vector<double>>(levelKey(m_level) + "-y");
        s_pathT.clear();
        s_pathY.clear();
        s_userHolding = false;
        resetBot();

        if (!m_uiLayer) return;
        auto guide = ClickGuide::create();
        guide->setID("click-guide"_spr);
        guide->setPosition({ 0.f, 40.f });
        m_uiLayer->addChild(guide, 100);
    }

    void resetLevel() {
        s_pending.clear();
        resetBot();
        PlayLayer::resetLevel();
        s_pending.clear();
        // Al volver a un checkpoint se borra lo grabado después de él
        double now = m_gameState.m_levelTime;
        while (!s_recording.empty() && s_recording.back() >= now) s_recording.pop_back();
        if (s_recording.size() % 2 == 1) s_recording.push_back(now);
        while (!s_pathT.empty() && s_pathT.back() >= now) {
            s_pathT.pop_back();
            s_pathY.pop_back();
        }
        if (m_player1) s_lastY = m_player1->getPositionY();
    }

    void levelComplete() {
        if (m_isPracticeMode && !s_recording.empty()) {
            if (s_recording.size() % 2 == 1) s_recording.push_back(m_gameState.m_levelTime);
            Mod::get()->setSavedValue(levelKey(m_level), s_recording);
            s_guide = s_recording;
            Mod::get()->setSavedValue(levelKey(m_level) + "-t", s_pathT);
            Mod::get()->setSavedValue(levelKey(m_level) + "-y", s_pathY);
            s_routeT = s_pathT;
            s_routeY = s_pathY;
        }
        PlayLayer::levelComplete();
    }
};

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        auto pl = PlayLayer::get();
        bool mine = pl && pl == static_cast<GJBaseGameLayer*>(this)
            && button == 1 && isPlayer1;
        if (!mine) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }

        double now = m_gameState.m_levelTime;

        if (pl->m_isPracticeMode) {
            s_userHolding = down;
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            // Solo guarda si cambia el estado (presionado / suelto)
            bool holding = s_recording.size() % 2 == 1;
            if (down != holding) s_recording.push_back(now);
            return;
        }

        s_userHolding = down;
        if (s_botActive) return; // el bot tiene el control

        double target = now;
        if (aicOn()) {
            // pares = presionar, impares = soltar
            for (size_t i = down ? 0 : 1; i < s_guide.size(); i += 2) {
                double early = s_guide[i] - now;
                if (early > 0 && early <= TOLERANCE) {
                    target = s_guide[i];
                    break;
                }
            }
        }

        // Mantiene el orden si ya hay un click esperando
        if (!s_pending.empty()) {
            target = std::max(target, s_pending.back().first + 1.0 / 240.0);
        }

        if (target > now) {
            s_pending.push_back({ target, down });
        } else {
            s_gameHolding = down;
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }
    }

    void send(bool down) {
        if (down == s_gameHolding) return;
        s_gameHolding = down;
        GJBaseGameLayer::handleButton(down, 1, true);
    }

    void runBot() {
        auto player = m_player1;
        if (!player) return;
        double now = m_gameState.m_levelTime;
        double y = player->getPositionY();
        double speed = y - s_lastY; // cuánto subió en el último tick
        s_lastY = y;

        bool flying = player->m_isShip || player->m_isDart;
        double ahead = now + 0.05;
        auto it = std::lower_bound(s_routeT.begin(), s_routeT.end(), ahead);
        bool usable = aicOn() && flying && it != s_routeT.end()
            && s_routeY.size() == s_routeT.size();

        double error = 0, future = 0;
        if (usable) {
            size_t i = it - s_routeT.begin();
            error = s_routeY[i] - y;
            future = s_routeY[i] - (y + speed * 12); // dónde estarás en 0.05 s
        }

        if (!s_botActive && usable && std::abs(error) > START_ERROR) {
            s_botActive = true;
            s_pending.clear();
        } else if (s_botActive && (!usable
                || (std::abs(error) < STOP_ERROR && std::abs(future) < START_ERROR))) {
            s_botActive = false;
            this->send(s_userHolding);
        }

        if (s_botActive) {
            // con gravedad invertida se presiona al revés
            this->send((future > 0) != player->m_isUpsideDown);
        }
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto pl = PlayLayer::get();
        if (pl && pl == static_cast<GJBaseGameLayer*>(this)) {
            while (!s_pending.empty() && s_pending.front().first <= m_gameState.m_levelTime) {
                bool down = s_pending.front().second;
                s_pending.erase(s_pending.begin());
                this->send(down);
            }

            if (pl->m_isPracticeMode) {
                // Guarda la altura unas 60 veces por segundo
                double now = m_gameState.m_levelTime;
                if (m_player1 && (s_pathT.empty() || now - s_pathT.back() >= 1.0 / 60.0)) {
                    s_pathT.push_back(now);
                    s_pathY.push_back(m_player1->getPositionY());
                }
            } else {
                this->runBot();
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};
