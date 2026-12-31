/* Clay: a layout library; the app declares the rows in view every frame. The
 * output is a list of rectangles and strings, and glyphs are left to the renderer. */
#define CLAY_IMPLEMENTATION
#include "clay.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "imstb_truetype.h"
#include "bench.h"

static const Clay_Color SURFACE = {30, 34, 48, 255};
static const Clay_Color INK = {225, 230, 240, 255};
static float advances[128];
static Clay_RenderCommandArray commands;

static Clay_Dimensions measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *user) {
    (void)user;
    float width = 0;
    for (int i = 0; i < text.length; i++) width += advances[text.chars[i] & 127];
    return (Clay_Dimensions){width, config->fontSize};
}

static void on_error(Clay_ErrorData error) { require(false, error.errorText.chars); }

static void load_font(void) {
    FILE *file = fopen(FONT_FILE, "rb");
    require(file, "font file");
    static unsigned char data[2 << 20];
    require(fread(data, 1, sizeof data, file) > 0, "font data");
    fclose(file);
    stbtt_fontinfo font;
    require(stbtt_InitFont(&font, data, 0), "font");
    float scale = stbtt_ScaleForMappingEmToPixels(&font, FONT_PX);
    for (int c = 32; c < 127; c++) {
        int advance, bearing;
        stbtt_GetCodepointHMetrics(&font, c, &advance, &bearing);
        advances[c] = advance * scale;
    }
}

static Clay_String string(const char *s) { return (Clay_String){.length = (int32_t)strlen(s), .chars = s}; }

static void label(const char *s) {
    CLAY_TEXT(string(s), CLAY_TEXT_CONFIG({.fontSize = FONT_PX, .textColor = INK, .wrapMode = CLAY_TEXT_WRAP_NONE}));
}

static void draw(void) {
    int from = feed_first(), to = feed_end();
    Clay_BeginLayout();
    CLAY({.id = CLAY_ID("root"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        CLAY({.id = CLAY_ID("head"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(HEAD_H)}, .padding = CLAY_PADDING_ALL(8)}, .backgroundColor = SURFACE}) {
            label("Ovel workspace");
        }
        CLAY({.id = CLAY_ID("body"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
            CLAY({.id = CLAY_ID("side"), .layout = {.sizing = {CLAY_SIZING_FIXED(SIDE_W), CLAY_SIZING_GROW(0)}, .padding = CLAY_PADDING_ALL(8)}, .backgroundColor = SURFACE}) {
                CLAY({.id = CLAY_ID("run"), .layout = {.sizing = {CLAY_SIZING_FIXED(60), CLAY_SIZING_FIXED(20)}}, .backgroundColor = {59, 130, 246, 255}}) {
                    label("Run");
                }
            }
            CLAY({.id = CLAY_ID("feed"),
                  .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(FEED_H)}, .padding = CLAY_PADDING_ALL(GAP), .childGap = GAP, .layoutDirection = CLAY_TOP_TO_BOTTOM},
                  .clip = {.vertical = true, .childOffset = {0, from * STEP - feed.scroll}}}) {
                for (int i = from; i < to; i++) {
                    CLAY({.id = CLAY_IDI("row", i),
                          .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ROW_H)}, .padding = {.left = 4}},
                          .backgroundColor = {(float)feed_red(i), (float)feed_green(i), (float)feed_blue(i), 255}}) {
                        label(feed_text(i));
                    }
                }
            }
        }
    }
    commands = Clay_EndLayout();
}

static void first(void) {
    load_font();
    uint32_t size = Clay_MinMemorySize();
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(size, malloc(size)), (Clay_Dimensions){WIN_W, WIN_H}, (Clay_ErrorHandler){on_error, 0});
    Clay_SetMeasureTextFunction(measure, 0);
    draw();
}

static void frame(enum kind kind, int i) {
    feed_change(kind, i);
    draw();
}

static long check(void) {
    int texts = 0;
    bool painted = false;
    for (int i = 0; i < commands.length; i++) {
        Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
        texts += c->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT;
        if (c->commandType != CLAY_RENDER_COMMAND_TYPE_RECTANGLE) continue;
        Clay_Color color = c->renderData.rectangle.backgroundColor;
        painted |= color.r == feed_red(HOT) && color.b == feed_blue(HOT);
    }
    require(painted == (feed_first() <= HOT), "the hot row shows its color");
    require(texts >= feed_end() - feed_first(), "every row has its text");
    return commands.length;
}

int main(void) { run("Clay 0.14", "commands", first, frame, check); }
