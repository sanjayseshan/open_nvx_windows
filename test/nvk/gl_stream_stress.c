/* Exercise dynamic vertex uploads and their lifetime within a GL batch.
 * No WineD3D: compare Zink/NVK against nvc0. Each frame draws 64 separate
 * colored tiles, then checks their centers with glReadPixels before presenting.
 * Modes cycle through per-draw orphaning, NOOVERWRITE ranges, synchronized
 * maps and BufferSubData. Expected colors differ for every tile and frame.
 * Build for Win98 with -mwindows -static-libgcc -lopengl32 -lgdi32 -luser32.
 * For direct Mesa loading on Win98, put the matching libgl-gdi/opengl32.dll
 * frontend and nvxogl32.dll beside the executable; nvx_nvk.dll may stay in
 * the system directory. The log records the renderer and loaded ICD path.
 * Usage: glstream.exe [seconds] [nvc0] [tc0] [index]
 * Add index to stream index buffers against a fixed per-frame vertex buffer.
 * Default: 60 seconds, automatic renderer and default context threading.
 */
#define WINVER 0x0400
#define _WIN32_WINNT 0x0400
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH 256
#define TILES 64
#define TILE_BYTES 128
#define BUFFER_BYTES (TILES * TILE_BYTES)

static FILE *log_file;
static PFNGLGENBUFFERSPROC gen_buffers;
static PFNGLBINDBUFFERPROC bind_buffer;
static PFNGLBUFFERDATAPROC buffer_data;
static PFNGLBUFFERSUBDATAPROC buffer_subdata;
static PFNGLMAPBUFFERRANGEPROC map_range;
static PFNGLFLUSHMAPPEDBUFFERRANGEPROC flush_range;
static PFNGLUNMAPBUFFERPROC unmap_buffer;
static PFNGLDELETEBUFFERSPROC delete_buffers;

struct vertex { GLfloat x, y, r, g, b; };
static unsigned char pixels[WIDTH * WIDTH * 4];
typedef int (WINAPI *choose_format_fn)(HDC, const PIXELFORMATDESCRIPTOR *);
typedef BOOL (WINAPI *set_format_fn)(HDC, int, const PIXELFORMATDESCRIPTOR *);
typedef BOOL (WINAPI *swap_fn)(HDC);

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_CLOSE) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(window, message, w, l);
}

static unsigned color(unsigned frame, unsigned tile, unsigned channel)
{
    return 32 + ((frame * (17 + channel * 2) + tile * (31 + channel * 4)
                  + channel * 47) % 192);
}

static void vertices(struct vertex *v, unsigned frame, unsigned tile)
{
    float x = (float)((tile % 8) * 32), y = (float)((tile / 8) * 32);
    for (unsigned i = 0; i < 4; i++) {
        v[i].x = x + ((i & 1) ? 31.0f : 1.0f);
        v[i].y = y + ((i & 2) ? 31.0f : 1.0f);
        v[i].r = color(frame, tile, 0) / 255.0f;
        v[i].g = color(frame, tile, 1) / 255.0f;
        v[i].b = color(frame, tile, 2) / 255.0f;
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR args, int show)
{
    (void)previous; (void)show;
    int index_stream = strstr(args, "index") != NULL;
    unsigned seconds = (unsigned)strtoul(args, NULL, 10);
    if (!seconds) seconds = 60;
    if (strstr(args, "nvc0")) _putenv("NVX_RENDERER=nvc0");
    if (strstr(args, "tc0")) _putenv("GALLIUM_THREAD=0");
    log_file = fopen("C:\\nvx_gl_stream.log", "a");
    if (!log_file) return 2;
    fprintf(log_file, "START seconds=%u nvc0=%u index=%u\n", seconds, strstr(args,"nvc0") != NULL, index_stream);
    fflush(log_file);
    WNDCLASSA wc = {0};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = "NVX GL stream stress";
    RegisterClassA(&wc);
    HWND window = CreateWindowA(wc.lpszClassName, "Dynamic vertex upload verification",
            WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 520, 550,
            NULL, NULL, instance, NULL);
    HDC dc = GetDC(window);
    HMODULE gl_module = GetModuleHandleA("opengl32.dll");
    choose_format_fn choose_format = (choose_format_fn)GetProcAddress(gl_module,"wglChoosePixelFormat");
    set_format_fn set_format = (set_format_fn)GetProcAddress(gl_module,"wglSetPixelFormat");
    swap_fn swap = (swap_fn)GetProcAddress(gl_module,"wglSwapBuffers");
    if (!choose_format) choose_format = ChoosePixelFormat;
    if (!set_format) set_format = SetPixelFormat;
    if (!swap) swap = SwapBuffers;
    PIXELFORMATDESCRIPTOR pfd = {0};
    pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA; pfd.cColorBits = 32;
    HGLRC context;
    if (!set_format(dc, choose_format(dc, &pfd), &pfd) ||
        !(context = wglCreateContext(dc)) || !wglMakeCurrent(dc, context)) {
        fprintf(log_file, "FAIL GL init error=%lu\n", GetLastError());
        fclose(log_file); return 2;
    }
    fprintf(log_file, "renderer=%s version=%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    char module_path[MAX_PATH] = {0};
    GetModuleFileNameA(GetModuleHandleA("nvxogl32.dll"),module_path,sizeof(module_path));
    fprintf(log_file, "ICD=%s\n", module_path);
    fflush(log_file);
#define LOAD(member, type, name) do { member = (type)wglGetProcAddress(name); \
    if (!(member)) { fprintf(log_file,"FAIL missing %s\n", name); fclose(log_file); return 2; } } while (0)
    LOAD(gen_buffers, PFNGLGENBUFFERSPROC, "glGenBuffers");
    LOAD(bind_buffer, PFNGLBINDBUFFERPROC, "glBindBuffer");
    LOAD(buffer_data, PFNGLBUFFERDATAPROC, "glBufferData");
    LOAD(buffer_subdata, PFNGLBUFFERSUBDATAPROC, "glBufferSubData");
    LOAD(map_range, PFNGLMAPBUFFERRANGEPROC, "glMapBufferRange");
    LOAD(flush_range, PFNGLFLUSHMAPPEDBUFFERRANGEPROC, "glFlushMappedBufferRange");
    LOAD(unmap_buffer, PFNGLUNMAPBUFFERPROC, "glUnmapBuffer");
    LOAD(delete_buffers, PFNGLDELETEBUFFERSPROC, "glDeleteBuffers");
    GLuint vb, ib;
    gen_buffers(1, &vb); gen_buffers(1, &ib);
    bind_buffer(GL_ELEMENT_ARRAY_BUFFER, ib);
    const GLushort indices[4] = {0,1,2,3};
    buffer_data(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
    bind_buffer(GL_ARRAY_BUFFER, vb);
    glViewport(0,0,WIDTH,WIDTH);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0,WIDTH,0,WIDTH,-1,1);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glDisable(GL_DITHER); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_COLOR_ARRAY);
    unsigned frames[4] = {0}, failures[4] = {0}, mismatches = 0, frame = 0;
    DWORD start = GetTickCount(), last_report = start;
    int stop = 0;
    while (!stop && (DWORD)(GetTickCount() - start) < seconds * 1000) {
        MSG msg;
        while (PeekMessageA(&msg,NULL,0,0,PM_REMOVE)) {
            if (msg.message == WM_QUIT) stop = 1;
            TranslateMessage(&msg); DispatchMessageA(&msg);
        }
        unsigned mode = (frame / 16) % 4;
        GLenum target = index_stream ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
        if (index_stream) {
            struct vertex all[TILES * 4];
            for (unsigned tile = 0; tile < TILES; tile++)
                vertices(all + tile * 4, frame, tile);
            buffer_data(GL_ARRAY_BUFFER, sizeof(all), all, GL_STREAM_DRAW);
        }
        buffer_data(target, BUFFER_BYTES, NULL, GL_STREAM_DRAW);
        glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
        for (unsigned tile = 0; tile < TILES; tile++) {
            struct vertex v[4]; vertices(v,frame,tile);
            GLushort dynamic_indices[4];
            for (unsigned i = 0; i < 4; i++) dynamic_indices[i] = tile * 4 + i;
            const void *data = index_stream ? (const void *)dynamic_indices : (const void *)v;
            unsigned bytes = index_stream ? sizeof(dynamic_indices) : sizeof(v);
            unsigned offset = mode == 1 ? tile * TILE_BYTES : 0;
            if (mode == 3) buffer_subdata(target,offset,bytes,data);
            else {
                GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT;
                if (mode == 0) flags |= GL_MAP_INVALIDATE_BUFFER_BIT;
                if (mode == 1) flags |= GL_MAP_UNSYNCHRONIZED_BIT;
                void *map = map_range(target,0,BUFFER_BYTES,flags);
                if (!map) {
                    fprintf(log_file,"FAIL map frame=%u tile=%u mode=%u error=%x\n",frame,tile,mode,glGetError());
                    fclose(log_file); return 3;
                }
                memcpy((char*)map+offset,data,bytes);
                flush_range(target,offset,bytes);
                if (!unmap_buffer(target)) {
                    fprintf(log_file,"FAIL unmap frame=%u tile=%u mode=%u\n",frame,tile,mode);
                    fclose(log_file); return 3;
                }
            }
            unsigned vertex_offset = index_stream ? 0 : offset;
            glVertexPointer(2,GL_FLOAT,sizeof(struct vertex),(void*)(uintptr_t)vertex_offset);
            glColorPointer(3,GL_FLOAT,sizeof(struct vertex),(void*)(uintptr_t)(vertex_offset+offsetof(struct vertex,r)));
            glDrawElements(GL_TRIANGLE_STRIP,4,GL_UNSIGNED_SHORT,index_stream ? (void*)(uintptr_t)offset : NULL);
        }
        glReadPixels(0,0,WIDTH,WIDTH,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        GLenum error = glGetError();
        if (error) {
            fprintf(log_file,"FAIL GL error=%x frame=%u mode=%u\n",error,frame,mode);
            fclose(log_file); return 3;
        }
        unsigned bad_tiles = 0;
        for (unsigned tile=0;tile<TILES;tile++) {
            unsigned pos = (((tile/8)*32+16)*WIDTH+(tile%8)*32+16)*4;
            int bad = 0;
            for (unsigned c=0;c<3;c++)
                bad |= abs((int)pixels[pos+c]-(int)color(frame,tile,c)) > 3;
            if (bad) {
                if (mismatches++ < 16)
                    fprintf(log_file,"BAD mode=%u frame=%u tile=%u expected=%u,%u,%u got=%u,%u,%u\n",
                        mode,frame,tile,color(frame,tile,0),color(frame,tile,1),color(frame,tile,2),
                        pixels[pos],pixels[pos+1],pixels[pos+2]);
                bad_tiles++;
            }
        }
        frames[mode]++; failures[mode] += bad_tiles != 0;
        swap(dc); frame++;
        if (GetTickCount()-last_report >= 2000) {
            fprintf(log_file,"progress frames=%u bad_tiles=%u modes=%u/%u,%u/%u,%u/%u,%u/%u\n",
                frame,mismatches,failures[0],frames[0],failures[1],frames[1],failures[2],frames[2],failures[3],frames[3]);
            fflush(log_file); last_report=GetTickCount();
        }
    }
    fprintf(log_file,"DONE frames=%u bad_tiles=%u modes=%u/%u,%u/%u,%u/%u,%u/%u\n",
        frame,mismatches,failures[0],frames[0],failures[1],frames[1],failures[2],frames[2],failures[3],frames[3]);
    fclose(log_file);
    delete_buffers(1,&vb); delete_buffers(1,&ib);
    wglMakeCurrent(NULL,NULL); wglDeleteContext(context); ReleaseDC(window,dc); DestroyWindow(window);
    return mismatches ? 1 : 0;
}
