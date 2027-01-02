/* Looks for a newer version. The address of the newest release leads to one that ends in its
 * tag, so following it is all it takes. The system's own curl does that: Windows, macOS and
 * nearly every Linux have it. Without it, or without a connection, there just is no answer.
 *
 * RS2_VERSION is only set in the downloads (tools/make_download.py). Other builds do not ask.
 * RS2_SHOWN is for the player to see, and is there in both (CMakeLists.txt). */
#include "update.h"
#include <stdio.h>
#include <string.h>

static const char mine[] = RS2_VERSION;
static SDL_Process *curl;
static char answer[512]; static size_t n_answer;
static char newer[32];

static int numbers(const char *s, int v[3]) {          /* how long "1.2.0" is; 0 if it is something else */
    int n = 0;
    return sscanf(s, "%5d.%5d.%5d%n", &v[0], &v[1], &v[2], &n) == 3 ? n : 0;
}
bool update_possible(void) { int v[3]; return numbers(mine, v) != 0; }
bool update_start(void) {
#ifdef _WIN32
    const char *nowhere = "NUL";
#else
    const char *nowhere = "/dev/null";
#endif
    const char *args[] = {"curl", "--silent", "--head", "--location", "--proto", "=https", "--max-time", "10",
                          "--output", nowhere, "--write-out", "%{url_effective}", RELEASES_PAGE, NULL};
    if (curl || !update_possible()) return false;
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(p, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);      /* no console window on Windows */
    curl = SDL_CreateProcessWithProperties(p);
    SDL_DestroyProperties(p);
    n_answer = 0; newer[0] = 0;
    return curl != NULL;
}
bool update_done(void) {
    if (!curl) return true;
    SDL_IOStream *out = SDL_GetProcessOutput(curl);
    size_t n = SDL_ReadIO(out, answer + n_answer, sizeof answer - 1 - n_answer);      /* does not wait */
    n_answer += n;
    if (n || SDL_GetIOStatus(out) == SDL_IO_STATUS_NOT_READY) return false;
    SDL_DestroyProcess(curl); curl = NULL;
    answer[n_answer] = 0;

    static const char tag[] = "/releases/tag/v";
    const char *at = strstr(answer, tag);
    int a[3], b[3], end = numbers(mine, b), d = 0;
    if (!at || !numbers(at + sizeof tag - 1, a)) return true;
    for (int i = 0; i < 3 && !d; i++) d = a[i] - b[i];
    if (d > 0 || (!d && mine[end] == '-')) snprintf(newer, sizeof newer, "%d.%d.%d", a[0], a[1], a[2]);      /* 1.2.0 is newer than 1.2.0-beta.1 */
    return true;
}
const char *update_version(void) { return newer; }
const char *update_mine(void) { return RS2_SHOWN; }
