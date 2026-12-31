// Dear ImGui: the app declares the window every frame; the output is the
// vertices for the GPU.
#include "bench.h"
#include "imgui.h"

static const ImU32 SURFACE = IM_COL32(30, 34, 48, 255);
static const ImU32 INK = IM_COL32(225, 230, 240, 255);

// What a renderer does with the font atlas, without a GPU to copy it to.
static void take_textures(ImDrawData *data) {
    if (!data->Textures) return;
    for (ImTextureData *tex : *data->Textures) {
        if (tex->Status == ImTextureStatus_WantCreate) tex->SetTexID((ImTextureID)1);
        if (tex->Status == ImTextureStatus_WantDestroy) {
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        } else {
            tex->SetStatus(ImTextureStatus_OK);
        }
    }
}

static void draw() {
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(WIN_W, WIN_H));
    ImGui::Begin("root", nullptr, flags | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList *list = ImGui::GetWindowDrawList();
    list->AddRectFilled(ImVec2(0, 0), ImVec2(WIN_W, HEAD_H), SURFACE);
    list->AddText(ImVec2(8, 12), INK, "Ovel workspace");
    list->AddRectFilled(ImVec2(0, HEAD_H), ImVec2(SIDE_W, WIN_H), SURFACE);
    ImGui::SetCursorPos(ImVec2(8, 48));
    ImGui::Button("Run", ImVec2(60, 20));
    ImGui::SetCursorPos(ImVec2(SIDE_W, HEAD_H));
    ImGui::BeginChild("feed", ImVec2(WIN_W - SIDE_W, FEED_H), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetScrollY(feed.scroll);
    list = ImGui::GetWindowDrawList();
    ImGuiListClipper clipper;
    clipper.Begin(feed.rows, STEP);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
            ImVec2 at = ImGui::GetCursorScreenPos();
            float width = ImGui::GetContentRegionAvail().x;
            list->AddRectFilled(at, ImVec2(at.x + width, at.y + ROW_H), IM_COL32(feed_red(i), feed_green(i), feed_blue(i), 255));
            list->AddText(ImVec2(at.x + 4, at.y + 1), INK, feed_text(i));
            ImGui::Dummy(ImVec2(width, ROW_H));
        }
    }
    ImGui::EndChild();
    ImGui::End();
    ImGui::Render();
    take_textures(ImGui::GetDrawData());
}

static void first() {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(WIN_W, WIN_H);
    io.DeltaTime = 1.0f / 60;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    require(io.Fonts->AddFontFromFileTTF(FONT_FILE, FONT_PX), "font");
    ImGuiStyle &style = ImGui::GetStyle();
    style.ItemSpacing = ImVec2(GAP, GAP);
    style.WindowPadding = ImVec2(GAP, GAP);
    draw();
    draw(); // A new child window lays its rows out on its second frame.
}

static void frame(enum kind kind, int i) {
    feed_change(kind, i);
    draw();
}

static long check() {
    const ImDrawData *data = ImGui::GetDrawData();
    ImU32 hot = IM_COL32(feed_red(HOT), feed_green(HOT), feed_blue(HOT), 255);
    bool painted = false;
    for (const ImDrawList *list : data->CmdLists)
        for (const ImDrawVert &v : list->VtxBuffer) painted |= v.col == hot;
    require(painted == (feed_first() <= HOT), "the hot row shows its color");
    require(data->TotalVtxCount > 2000, "the rows have glyphs");
    return data->TotalVtxCount;
}

int main() { run("Dear ImGui 1.93", "vertices", first, frame, check); }
