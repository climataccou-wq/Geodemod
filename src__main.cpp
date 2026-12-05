#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/web.hpp>
#include <set>
#include <sstream>
#include <algorithm>

using namespace geode::prelude;

static std::string jsonEscape(std::string const& s) {
    std::string o;
    o.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) o += fmt::format("\\u{:04x}", (int)c);
                else o += (char)c;
        }
    }
    return o;
}

static std::string trim(std::string s) {
    auto issp = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && issp(s.front())) s.erase(s.begin());
    while (!s.empty() && issp(s.back())) s.pop_back();
    return s;
}

struct Selection {
    std::vector<GameObject*> objs;
    CCPoint center{0, 0};
    float w = 0, h = 0;
};

static bool collectSelection(Selection& s) {
    auto ui = EditorUI::get();
    if (!ui) return false;
    auto arr = ui->getSelectedObjects();
    if (!arr || arr->count() == 0) return false;
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (auto obj : CCArrayExt<GameObject*>(arr)) {
        if (!obj) continue;
        s.objs.push_back(obj);
        auto p = obj->getPosition();
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    if (s.objs.empty()) return false;
    s.center = ccp((minX + maxX) / 2.f, (minY + maxY) / 2.f);
    s.w = (maxX - minX) / 30.f;
    s.h = (maxY - minY) / 30.f;
    return true;
}

class AIPanel : public Popup<> {
protected:
    TextInput* m_keyInput = nullptr;
    TextInput* m_modelInput = nullptr;
    TextInput* m_idsInput = nullptr;
    TextInput* m_promptInput = nullptr;
    CCLabelBMFont* m_status = nullptr;
    EventListener<web::WebTask> m_listener;
    bool m_busy = false;
    CCPoint m_center{0, 0};
    std::set<int> m_allowed;

    void addLabel(char const* text, float y) {
        auto l = CCLabelBMFont::create(text, "chatFont.fnt");
        l->setScale(0.7f);
        m_mainLayer->addChildAtPosition(l, Anchor::Center, {0, y});
    }

    TextInput* addInput(char const* placeholder, float y, int maxChars) {
        auto in = TextInput::create(320.f, placeholder);
        in->setMaxCharCount(maxChars);
        m_mainLayer->addChildAtPosition(in, Anchor::Center, {0, y});
        return in;
    }

    bool setup() override {
        this->setTitle("DeepSeek Decorator");

        auto mod = Mod::get();

        addLabel("DeepSeek API key", 100.f);
        m_keyInput = addInput("sk-...", 78.f, 120);
        m_keyInput->setString(mod->getSavedValue<std::string>("api-key", ""));

        addLabel("Model", 54.f);
        m_modelInput = addInput("deepseek-v4-flash", 32.f, 60);
        m_modelInput->setString(mod->getSavedValue<std::string>("model", "deepseek-v4-flash"));

        addLabel("Allowed deco object IDs (empty = IDs of selection)", 8.f);
        m_idsInput = addInput("e.g. 211,212,213", -14.f, 200);
        m_idsInput->setFilter("0123456789, ");
        m_idsInput->setString(mod->getSavedValue<std::string>("allowed-ids", ""));

        addLabel("Describe the decoration (English works best)", -38.f);
        m_promptInput = addInput("neon cyber frame with glowing pillars", -60.f, 300);

        m_status = CCLabelBMFont::create("", "chatFont.fnt");
        m_status->setScale(0.7f);
        m_mainLayer->addChildAtPosition(m_status, Anchor::Center, {0, -90.f});

        auto go = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Decorate"), this, menu_selector(AIPanel::onGenerate)
        );
        m_buttonMenu->addChildAtPosition(go, Anchor::Center, {0, -118.f});

        return true;
    }

    void setStatus(std::string const& text, bool error = false) {
        m_status->setString(text.c_str());
        m_status->setColor(error ? ccColor3B{255, 100, 100} : ccColor3B{255, 255, 255});
    }

    void onGenerate(CCObject*) {
        if (m_busy) return;

        std::string key = trim(m_keyInput->getString());
        std::string model = trim(m_modelInput->getString());
        std::string idsStr = trim(m_idsInput->getString());
        std::string prompt = trim(m_promptInput->getString());

        if (key.empty()) return setStatus("Enter your DeepSeek API key", true);
        if (model.empty()) model = "deepseek-v4-flash";
        if (prompt.empty()) return setStatus("Describe the decoration first", true);

        Selection sel;
        if (!collectSelection(sel)) return setStatus("Select object(s) in the editor first", true);

        auto mod = Mod::get();
        mod->setSavedValue<std::string>("api-key", key);
        mod->setSavedValue<std::string>("model", model);
        mod->setSavedValue<std::string>("allowed-ids", idsStr);

        m_allowed.clear();
        {
            std::stringstream ss(idsStr);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                tok = trim(tok);
                if (tok.empty()) continue;
                int v = std::atoi(tok.c_str());
                if (v > 0) m_allowed.insert(v);
            }
        }
        if (m_allowed.empty()) {
            for (auto o : sel.objs) m_allowed.insert(o->m_objectID);
        }
        m_center = sel.center;

        std::string allowedList;
        for (int id : m_allowed) allowedList += fmt::format("{},", id);
        if (!allowedList.empty()) allowedList.pop_back();

        std::string objList;
        int shown = 0;
        for (auto o : sel.objs) {
            if (shown++ >= 40) break;
            auto p = o->getPosition();
            objList += fmt::format(
                "id={} dx={:.2f} dy={:.2f} rot={:.0f} sx={:.2f} sy={:.2f}\n",
                o->m_objectID,
                (p.x - sel.center.x) / 30.f, (p.y - sel.center.y) / 30.f,
                o->getRotation(), o->getScaleX(), o->getScaleY()
            );
        }

        std::string sys =
            "You are an expert Geometry Dash level decorator. You design decoration around the objects "
            "the player selected in the level editor. Reply with ONE JSON object and nothing else, in exactly "
            "this format: {\"objects\":[{\"id\":<int>,\"dx\":<number>,\"dy\":<number>,\"rot\":<number>,"
            "\"sx\":<number>,\"sy\":<number>}]}. Rules: dx and dy are in blocks (1 block = 30 units) relative "
            "to the center of the selection; x grows to the right, y grows upward. rot is rotation in degrees. "
            "sx and sy are scales between 0.2 and 4. Use ONLY object ids from the allowed list. Do not place "
            "decoration exactly on top of the selected objects. Build a high quality composition: layered depth "
            "(large shapes behind, small details in front), rhythm, symmetry or deliberate asymmetry, varied "
            "sizes and rotations, clean spacing, and follow the style described by the user. Keep everything "
            "within about 12 blocks of the selection. Use at most 120 objects.";

        std::string usr = fmt::format(
            "Decoration request: {}\n"
            "Selection size: {:.1f} x {:.1f} blocks, {} object(s). Selected objects:\n{}"
            "Allowed object ids: {}",
            prompt, sel.w, sel.h, sel.objs.size(), objList, allowedList
        );

        std::string body = fmt::format(
            R"({{"model":"{}","messages":[{{"role":"system","content":"{}"}},{{"role":"user","content":"{}"}}],)"
            R"("response_format":{{"type":"json_object"}},"max_tokens":4000,"temperature":0.8,"stream":false}})",
            jsonEscape(model), jsonEscape(sys), jsonEscape(usr)
        );

        auto req = web::WebRequest();
        req.header("Content-Type", "application/json");
        req.header("Authorization", fmt::format("Bearer {}", key));
        req.bodyString(body);

        m_busy = true;
        setStatus("DeepSeek is designing... (can take up to a minute)");

        m_listener.bind([this](web::WebTask::Event* e) {
            if (auto res = e->getValue()) {
                m_busy = false;
                this->handleResponse(res);
            } else if (e->isCancelled()) {
                m_busy = false;
                setStatus("Request cancelled", true);
            }
        });
        m_listener.setFilter(req.post("https://api.deepseek.com/chat/completions"));
    }

    void handleResponse(web::WebResponse* res) {
        if (!res->ok()) {
            log::error("DeepSeek HTTP {}: {}", res->code(), res->string().unwrapOr(""));
            if (res->code() == 401) return setStatus("401: wrong API key", true);
            if (res->code() == 402) return setStatus("402: not enough balance", true);
            return setStatus(fmt::format("HTTP error {}", res->code()), true);
        }

        auto json = res->json();
        if (json.isErr()) return setStatus("Bad response from DeepSeek", true);
        auto root = json.unwrap();

        auto content = root["choices"][size_t(0)]["message"]["content"].asString();
        if (content.isErr()) return setStatus("Empty answer from DeepSeek", true);

        auto parsed = matjson::parse(content.unwrap());
        if (parsed.isErr()) {
            log::error("Model returned invalid JSON: {}", content.unwrap());
            return setStatus("Model returned invalid JSON, try again", true);
        }
        auto data = parsed.unwrap();
        auto list = data["objects"].asArray();
        if (list.isErr()) return setStatus("No objects in answer, try again", true);

        auto ui = EditorUI::get();
        auto lel = ui ? ui->m_editorLayer : nullptr;
        if (!lel) return setStatus("Editor not found", true);

        int created = 0;
        for (auto o : list.unwrap()) {
            if (created >= 150) break;
            int id = (int)o["id"].asDouble().unwrapOr(0.0);
            if (!m_allowed.count(id)) continue;

            double dx = std::clamp(o["dx"].asDouble().unwrapOr(0.0), -60.0, 60.0);
            double dy = std::clamp(o["dy"].asDouble().unwrapOr(0.0), -60.0, 60.0);
            double rot = o["rot"].asDouble().unwrapOr(0.0);
            double sx = std::clamp(o["sx"].asDouble().unwrapOr(1.0), 0.2, 4.0);
            double sy = std::clamp(o["sy"].asDouble().unwrapOr(1.0), 0.2, 4.0);

            CCPoint pos = m_center + ccp((float)dx * 30.f, (float)dy * 30.f);
            auto obj = lel->createObject(id, pos, true);
            if (!obj) continue;
            obj->setRotation((float)rot);
            obj->setScaleX((float)sx);
            obj->setScaleY((float)sy);
            created++;
        }

        if (created == 0) return setStatus("Nothing placed (wrong IDs?), try again", true);
        setStatus(fmt::format("Done! Placed {} objects. Use Undo to revert.", created));
    }

public:
    static AIPanel* create() {
        auto ret = new AIPanel();
        if (ret->initAnchored(380.f, 290.f)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(AIEditorUI, EditorUI) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorUI::init(lel)) return false;

        auto win = CCDirector::get()->getWinSize();
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("AI"), this, menu_selector(AIEditorUI::onAI)
        );
        auto menu = CCMenu::create();
        menu->setPosition({0, 0});
        btn->setPosition({win.width - 40.f, win.height - 150.f});
        menu->addChild(btn);
        this->addChild(menu, 100);
        return true;
    }

    void onAI(CCObject*) {
        if (auto p = AIPanel::create()) p->show();
    }
};
