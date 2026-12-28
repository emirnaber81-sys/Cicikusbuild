#include "EditorBridge.hpp"
#include "Style.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <sstream>

using namespace geode::prelude;

namespace autodeco {

// originals hidden by the last runs (kept alive with Ref so "Undo" can safely restore them)
static std::vector<Ref<GameObject>> s_hidden;

static bool isModOutput(GameObject* o, int layer) {
    return o->m_editorLayer == layer || o->m_editorLayer2 == layer;
}

Collected collectFromEditor(LevelEditorLayer* editor, int decoLayer) {
    Collected out;
    if (!editor || !editor->m_objects) return out;

    for (auto obj : CCArrayExt<GameObject*>(editor->m_objects)) {
        if (!obj) continue;

        // speed portals (needed to convert music time to x)
        switch (obj->m_objectID) {
            case 200: out.info.speedChanges.push_back({obj->getPositionX(), 1}); break;
            case 201: out.info.speedChanges.push_back({obj->getPositionX(), 0}); break;
            case 202: out.info.speedChanges.push_back({obj->getPositionX(), 2}); break;
            case 203: out.info.speedChanges.push_back({obj->getPositionX(), 3}); break;
            case 1334: out.info.speedChanges.push_back({obj->getPositionX(), 4}); break;
            default: break;
        }

        if (isModOutput(obj, decoLayer)) continue; // our own previous output
        if (obj->m_isNoTouch) continue;            // no hitbox / pure decoration

        RawObject r;
        switch (obj->m_objectType) {
            case GameObjectType::Solid: r.kind = Kind::Block; break;
            case GameObjectType::Slope: r.kind = Kind::Slope; break;
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard: r.kind = Kind::Hazard; break;
            default: continue; // portals, pads, triggers, decoration: left alone
        }
        r.id = obj->m_objectID;
        r.x = obj->getPositionX();
        r.y = obj->getPositionY();
        r.rot = obj->getRotation();
        r.sx = std::abs(obj->m_scaleX) < 0.001f ? 1.f : std::abs(obj->m_scaleX);
        r.sy = std::abs(obj->m_scaleY) < 0.001f ? 1.f : std::abs(obj->m_scaleY);
        r.flipX = obj->m_isFlipX;
        r.flipY = obj->m_isFlipY;
        if (obj->m_groups) {
            int n = std::min<int>(obj->m_groupCount, 10);
            for (int i = 0; i < n; ++i) {
                int g = (*obj->m_groups)[i];
                if (g > 0) r.groups.push_back(g);
            }
        }
        out.raw.push_back(std::move(r));
        out.handles.push_back(obj);
    }

    if (auto settings = editor->m_levelSettings) {
        out.info.startSpeed = static_cast<int>(settings->m_startSpeed);
        out.info.songOffset = settings->m_songOffset;
        out.info.guidelines = std::string(settings->m_guidelineString);
    }
    return out;
}

int applyToEditor(LevelEditorLayer* editor, Collected const& src, GenResult const& gen) {
    if (!editor || gen.objects.empty()) return 0;

    log::info("AutoDeco: creating {} objects", gen.objects.size());
    int created = 0;
    constexpr size_t kChunk = 150;
    for (size_t i = 0; i < gen.objects.size(); i += kChunk) {
        std::string chunk;
        for (size_t j = i; j < std::min(gen.objects.size(), i + kChunk); ++j) chunk += gen.objects[j];
        if (auto arr = editor->createObjectsFromString(chunk, true, true)) created += static_cast<int>(arr->count());
    }
    log::info("AutoDeco: created {} objects, hiding originals", created);

    for (auto idx : gen.hideIndices) {
        if (idx < src.handles.size() && src.handles[idx]) {
            src.handles[idx]->m_isHide = true;
            s_hidden.push_back(src.handles[idx]);
        }
    }
    log::info("AutoDeco: done");
    return created;
}

int undoDeco(LevelEditorLayer* editor, int decoLayer) {
    if (!editor || !editor->m_objects) return 0;

    std::vector<GameObject*> victims;
    for (auto obj : CCArrayExt<GameObject*>(editor->m_objects))
        if (obj && isModOutput(obj, decoLayer)) victims.push_back(obj);
    for (auto v : victims) editor->removeObject(v, true);

    if (!s_hidden.empty()) {
        for (auto& h : s_hidden) if (h && h->getParent()) h->m_isHide = false;
        s_hidden.clear();
    } else {
        // after a restart we no longer know which ones we hid: restore every hidden non-mod object
        for (auto obj : CCArrayExt<GameObject*>(editor->m_objects))
            if (obj && !isModOutput(obj, decoLayer) && obj->m_isHide) obj->m_isHide = false;
    }
    return static_cast<int>(victims.size());
}

std::vector<int> discoverGlowObjects() {
    static std::vector<int> cache;
    static bool done = false;
    if (done) return cache;
    done = true;
    auto toolbox = ObjectToolbox::sharedState();
    if (!toolbox) return cache;
    for (int id = 1; id < 3000 && cache.size() < 24; ++id) {
        char const* frame = toolbox->intKeyToFrame(id);
        if (!frame) continue;
        std::string name = frame;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
        if (name.find("glow") != std::string::npos) cache.push_back(id);
    }
    return cache;
}

GenOptions optionsFromSettings() {
    auto mod = Mod::get();
    GenOptions o;
    o.hideOriginals = mod->getSettingValue<bool>("hide-originals");
    o.useGlow = mod->getSettingValue<bool>("use-glow");
    o.inheritGroups = mod->getSettingValue<bool>("inherit-groups");
    o.maxObjects = static_cast<int>(mod->getSettingValue<int64_t>("max-objects"));
    o.editorLayer = static_cast<int>(mod->getSettingValue<int64_t>("editor-layer"));
    o.channelStart = static_cast<int>(mod->getSettingValue<int64_t>("channel-start"));
    o.emberGroup = static_cast<int>(mod->getSettingValue<int64_t>("ember-group"));
    o.zGlow = zLayerFromName(mod->getSettingValue<std::string>("z-glow"), o.zGlow);
    o.zFill = zLayerFromName(mod->getSettingValue<std::string>("z-fill"), o.zFill);
    o.zCrust = zLayerFromName(mod->getSettingValue<std::string>("z-accent"), o.zCrust);
    o.zEmber = zLayerFromName(mod->getSettingValue<std::string>("z-ember"), o.zEmber);
    o.zMountain = zLayerFromName(mod->getSettingValue<std::string>("z-mountain"), o.zMountain);
    o.zHazard = zLayerFromName(mod->getSettingValue<std::string>("z-hazard"), o.zHazard);
    o.zHazardGlow = o.zGlow;
    o.seed = static_cast<unsigned>(std::time(nullptr));

    std::vector<int> ids;
    std::stringstream ss(mod->getSettingValue<std::string>("extra-object-ids"));
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        try { ids.push_back(std::stoi(tok)); } catch (...) {}
    }
    if (!ids.empty()) o.allowedExtraIds = ids;

    if (mod->getSettingValue<bool>("use-glow-objects")) o.glowObjectIds = discoverGlowObjects();
    return o;
}

} // namespace autodeco
