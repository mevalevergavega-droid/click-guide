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

static std::vector<double> s_pathX, s_routeX; // posición horizontal
static std::string s_rating;   // PERFECT / EARLY / LATE
static double s_ratingLeft = 0;

static void rate(double now, bool down) {
    double best = 10;
    // pares = presionar, impares = soltar
    for (size_t i = down ? 0 : 1; i < s_guide.size(); i += 2) {
        double diff = now - s_guide[i];
        if (std::abs(diff) < std::abs(best)) best = diff;
    }
    if (std::abs(best) > 0.15) s_rating = "MISS";
    else {
        int ms = static_cast<int>(std::round(best * 1000));
        std::string word = std::abs(best) <= 0.009 ? "PERFECT"
            : std::abs(best) <= 0.025 ? "OK"
            : best < 0 ? "EARLY" : "LATE";
        s_rating = word + (ms > 0 ? " +" : " ") + std::to_string(ms) + "ms";
    }
    s_ratingLeft = 0.5;
}

static double routeX(double t) {
    auto it = std::lower_bound(s_routeT.begin(), s_routeT.end(), t);
    if (it == s_routeT.begin()) return s_routeX.front();
    if (it == s_routeT.end()) return s_routeX.back();
    size_t i = it - s_routeT.begin();
    double f = (t - s_routeT[i - 1]) / (s_routeT[i] - s_routeT[i - 1]);
    return s_routeX[i - 1] + (s_routeX[i] - s_routeX[i - 1]) * f;
}

class ClickGuide : public CCNode {
protected:
    CCDrawNode* m_draw = nullptr;
    CCLabelBMFont* m_label = nullptr;
    double m_lastSound = 0;

    // Suena un tic al presionar y al soltar un hold
    void playCues(double now) {
        double last = m_lastSound;
        m_lastSound = now;
        if (now <= last || !Mod::get()->getSettingValue<bool>("sound")) return;
        double lead = Mod::get()->getSettingValue<int64_t>("sound-lead") / 1000.0;
        for (size_t i = 0; i < s_guide.size(); i++) {
            if (i % 2 == 1 && s_guide[i] - s_guide[i - 1] <= 0.15) continue;
            double t = s_guide[i] - lead;
            if (t > last && t <= now) {
                FMODAudioEngine::sharedEngine()->playEffect("counter003.ogg");
                break;
            }
        }
    }

    static constexpr float HEIGHT = 220.f; // alto de la torre
    static constexpr float BOTTOM = 42.f;  // medio ancho abajo
    static constexpr float TOP = 16.f;     // medio ancho arriba
    static constexpr float AHEAD = 1.2f;   // segundos visibles

    bool init() override {
        if (!CCNode::init()) return false;
        m_draw = CCDrawNode::create();
        this->addChild(m_draw);
        m_label = CCLabelBMFont::create("", "bigFont.fnt");
        m_label->setScale(0.4f);
        m_label->setPosition({ 0.f, -18.f });
        this->addChild(m_label);
        this->scheduleUpdate();
        return true;
    }

    // Perspectiva: lo lejano se ve más junto y angosto
    static float height(double t) {
        float f = static_cast<float>(t) / AHEAD;
        return HEIGHT * (1.8f * f / (1.f + 0.8f * f));
    }
    static float width(float y) {
        return BOTTOM + (TOP - BOTTOM) * (y / HEIGHT);
    }

    void quad(CCDrawNode* node, CCPoint a, CCPoint b, CCPoint c, CCPoint d, ccColor4F color) {
        CCPoint v[4] = { a, b, c, d };
        // CCDrawNode necesita el color multiplicado por la transparencia
        ccColor4F c2 = { color.r * color.a, color.g * color.a, color.b * color.a, color.a };
        node->drawPolygon(v, 4, c2, 0.f, c2);
    }

    // Franja de la torre entre dos alturas
    void slab(float y1, float y2, float scale, ccColor4F color) {
        float w1 = width(y1) * scale, w2 = width(y2) * scale;
        this->quad(m_draw, { -w1, y1 }, { w1, y1 }, { w2, y2 }, { -w2, y2 }, color);
    }

    void tower() {
        ccColor4F rail = { 0.5f, 0.85f, 0.65f, 0.6f };
        this->slab(0.f, HEIGHT, 1.f, { 0.f, 0.f, 0.f, 0.4f });
        for (float side : { -1.f, 1.f }) {
            this->quad(m_draw, { side * BOTTOM, 0.f }, { side * (BOTTOM + 5.f), 0.f },
                { side * (TOP + 3.f), HEIGHT }, { side * TOP, HEIGHT }, rail);
        }
        for (int i = 1; i <= 4; i++) {
            float y = height(AHEAD * i / 4.0);
            this->slab(y - 1.f, y + 1.f, 1.f, { 0.5f, 0.85f, 0.65f, 0.3f });
        }
        this->slab(-2.f, 3.f, 1.25f, { 1.f, 1.f, 1.f, 1.f }); // línea "ahora"
    }

    void update(float dt) override {
        auto pl = PlayLayer::get();
        if (!pl) return;
        double now = pl->m_gameState.m_levelTime;
        auto bars = static_cast<CCDrawNode*>(
            pl->m_objectLayer->getChildByID("level-bars"_spr));

        m_draw->clear();
        if (bars) bars->clear();
        m_label->setString("");
        s_ratingLeft -= dt;

        if (s_guide.empty()) {
            if (pl->m_isPracticeMode) m_label->setString("GRABANDO");
            return;
        }
        if (!pl->m_isPracticeMode) this->playCues(now);
        this->tower();

        bool hasRoute = !s_routeT.empty() && s_routeX.size() == s_routeT.size()
            && s_routeY.size() == s_routeT.size();

        for (size_t i = 0; i + 1 < s_guide.size(); i += 2) {
            double start = s_guide[i] - now;
            double end = s_guide[i + 1] - now;
            if (end < -0.5 || start > 3.0) continue;

            // Franja dentro del nivel
            if (bars && hasRoute) {
                float x1 = routeX(s_guide[i]);
                float x2 = std::max<float>(routeX(s_guide[i + 1]), x1 + 4.f);
                float y = pl->m_player1->getPositionY();
                this->quad(bars, { x1, y - 600.f }, { x2, y - 600.f },
                    { x2, y + 600.f }, { x1, y + 600.f }, { 0.4f, 0.9f, 0.55f, 0.15f });
                this->quad(bars, { x1, y - 600.f }, { x1 + 2.f, y - 600.f },
                    { x1 + 2.f, y + 600.f }, { x1, y + 600.f }, { 0.7f, 1.f, 0.8f, 0.45f });
            }

            // Bloque que cae por la torre
            if (end < 0 || start > AHEAD) continue;
            float y1 = height(std::max(start, 0.0));
            float y2 = std::max(height(std::min(end, (double)AHEAD)), y1 + 6.f);
            bool active = start <= 0;
            bool hold = s_guide[i + 1] - s_guide[i] > 0.15;
            ccColor4F color = active ? ccColor4F{ 0.5f, 0.9f, 0.6f, 0.95f }
                            : hold   ? ccColor4F{ 1.f, 0.65f, 0.1f, 0.95f }
                                     : ccColor4F{ 0.2f, 0.75f, 1.f, 0.95f };
            ccColor4F shade = { color.r * 0.5f, color.g * 0.5f, color.b * 0.5f, 1.f };
            this->slab(y1 - 6.f, y1, 0.85f, shade); // cara de abajo (efecto 3D)
            this->slab(y1, y2, 0.85f, color);
        }

        if (s_ratingLeft > 0 && !pl->m_isPracticeMode) m_label->setString(s_rating.c_str());
        else if (s_botActive) m_label->setString("BOT");
        else if (aicOn() && !pl->m_isPracticeMode) m_label->setString("AIC ON");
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
        s_routeX = Mod::get()->getSavedValue<std::vector<double>>(levelKey(m_level) + "-x");
        s_pathT.clear();
        s_pathY.clear();
        s_pathX.clear();
        s_ratingLeft = 0;
        s_userHolding = false;
        resetBot();

        auto bars = CCDrawNode::create();
        bars->setID("level-bars"_spr);
        m_objectLayer->addChild(bars, 1000);

        if (!m_uiLayer) return;
        auto guide = ClickGuide::create();
        guide->setID("click-guide"_spr);
        auto size = CCDirector::get()->getWinSize();
        guide->setPosition({ 70.f, size.height / 2.f - 100.f });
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
            s_pathX.pop_back();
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
            Mod::get()->setSavedValue(levelKey(m_level) + "-x", s_pathX);
            s_routeX = s_pathX;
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
        if (!s_guide.empty()) rate(now, down);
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
                    s_pathX.push_back(m_player1->getPositionX());
                }
            } else {
                this->runBot();
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};
