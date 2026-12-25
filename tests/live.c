/* Runs the real program with a virtual Xbox controller and measures what comes
 * out: mouse smoothness, scrolling and flick timing. The output device is
 * grabbed, so nothing reaches the desktop. Takes about 15 seconds.
 *
 *   live <gptokeyb2> <config.ini>
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/uinput.h>

#define OUTPUT_NAME "Fake Keyboard Mouse"
#define PAD_ONLY    "0x045e/0x028e"
#define MAX_EVENTS  20000

static int pad = -1;
static int out = -1;
static int failed = 0;

static struct input_event events[MAX_EVENTS];
static int event_count = 0;


static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}


static double event_time(const struct input_event *ev)
{
    return ev->input_event_sec + ev->input_event_usec / 1e6;
}


static void pad_send(int type, int code, int value)
{
    struct input_event ev = { .type = type, .code = code, .value = value };

    if (write(pad, &ev, sizeof(ev)) != sizeof(ev))
        perror("virtual controller");
}


static void axis(int code, int value)
{
    pad_send(EV_ABS, code, value);
    pad_send(EV_SYN, SYN_REPORT, 0);
}


static bool pad_create(void)
{
    static const int buttons[] = {
        BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START,
        BTN_MODE, BTN_THUMBL, BTN_THUMBR };
    static const struct { int code, min, max; } axes[] = {
        { ABS_X, -32768, 32767 }, { ABS_Y, -32768, 32767 },
        { ABS_RX, -32768, 32767 }, { ABS_RY, -32768, 32767 },
        { ABS_Z, 0, 255 }, { ABS_RZ, 0, 255 },
        { ABS_HAT0X, -1, 1 }, { ABS_HAT0Y, -1, 1 } };
    struct uinput_user_dev dev = {
        .name = "gptokeyb2 test pad",
        .id = { .bustype = BUS_USB, .vendor = 0x045e, .product = 0x028e, .version = 0x110 } };

    pad = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (pad < 0)
        return false;

    ioctl(pad, UI_SET_EVBIT, EV_KEY);
    for (size_t i=0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
        ioctl(pad, UI_SET_KEYBIT, buttons[i]);

    ioctl(pad, UI_SET_EVBIT, EV_ABS);
    for (size_t i=0; i < sizeof(axes) / sizeof(axes[0]); i++)
    {
        ioctl(pad, UI_SET_ABSBIT, axes[i].code);
        dev.absmin[axes[i].code] = axes[i].min;
        dev.absmax[axes[i].code] = axes[i].max;
    }

    return write(pad, &dev, sizeof(dev)) == sizeof(dev) && ioctl(pad, UI_DEV_CREATE) == 0;
}


/* The service may be running with an output device of the same name, so only
 * look at devices that were not there before our copy started. */
static int list_devices(char names[][32], int max)
{
    DIR *dir = opendir("/dev/input");
    struct dirent *entry;
    int count = 0;

    while (dir != NULL && (entry = readdir(dir)) != NULL && count < max)
    {
        if (strncmp(entry->d_name, "event", 5) == 0)
            snprintf(names[count++], 32, "%.31s", entry->d_name);
    }

    if (dir != NULL)
        closedir(dir);

    return count;
}


static bool grab_output(char before[][32], int before_count)
{
    static char names[512][32];

    for (int tries=0; tries < 100; tries++)
    {
        int count = list_devices(names, 512);

        for (int i=0; i < count; i++)
        {
            char path[64], name[128] = "";
            bool old = false;

            for (int j=0; j < before_count; j++)
                old |= (strcmp(before[j], names[i]) == 0);

            if (old)
                continue;

            snprintf(path, sizeof(path), "/dev/input/%.31s", names[i]);
            int fd = open(path, O_RDONLY | O_NONBLOCK);
            if (fd < 0)
                continue;

            ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
            if (strcmp(name, OUTPUT_NAME) == 0 && ioctl(fd, EVIOCGRAB, 1) == 0)
            {
                int clock = CLOCK_MONOTONIC;
                ioctl(fd, EVIOCSCLOCKID, &clock);
                out = fd;
                return true;
            }

            close(fd);
        }

        usleep(100000);
    }

    return false;
}


/* Collect the output for a while. Moving axes are jittered like a real stick. */
static void collect(int ms, int axis_code, int value)
{
    double end = now() + ms / 1000.0, next = 0;
    int jitter = 0;

    while (now() < end)
    {
        struct pollfd pfd = { .fd = out, .events = POLLIN };

        if (axis_code >= 0 && now() >= next)
        {
            jitter = 40 - jitter;
            axis(axis_code, value - (value > 0 ? jitter : -jitter));
            next = now() + 0.015;
        }

        poll(&pfd, 1, 1);
        while (event_count < MAX_EVENTS &&
               read(out, &events[event_count], sizeof(events[0])) == sizeof(events[0]))
            event_count++;
    }
}


static void check(bool ok, const char *name)
{
    printf("%s  %s: ", ok ? "ok  " : "FAIL", name);
    failed += !ok;
}


static void test_mouse(int percent)
{
    char name[32];
    int updates = 0, late = 0;
    double last = 0, gap = 0;
    long pixels = 0;

    event_count = 0;
    collect(1500, ABS_X, 32767 * percent / 100);
    axis(ABS_X, 0);

    for (int i=0; i < event_count; i++)
    {
        if (events[i].type != EV_REL || events[i].code != REL_X)
            continue;

        double t = event_time(&events[i]);
        if (updates++ > 0 && t - last > gap)
            gap = t - last;

        last = t;
        pixels += events[i].value;
    }

    collect(100, -1, 0);
    event_count = 0;
    collect(200, -1, 0);
    for (int i=0; i < event_count; i++)
        late += (events[i].type == EV_REL);

    // a 60 Hz screen needs an update every frame, or the pointer stutters
    snprintf(name, sizeof(name), "mouse, %d%% push", percent);
    check(updates > 1 && gap < 0.017 && late == 0, name);
    printf("%.0f px/s, %.0f updates/s, longest gap %.1f ms, %d after letting go\n",
        pixels / 1.5, updates / 1.5, gap * 1000, late);
}


static void test_scroll(void)
{
    int steps = 0, biggest = 0;

    event_count = 0;
    collect(1500, ABS_RY, 32767);
    axis(ABS_RY, 0);
    collect(200, -1, 0);

    for (int i=0; i < event_count; i++)
    {
        if (events[i].type == EV_REL && events[i].code == REL_WHEEL_HI_RES)
        {
            steps++;
            if (abs(events[i].value) > biggest)
                biggest = abs(events[i].value);
        }
    }

    check(steps > 0 && biggest < 120, "scrolling in small steps");
    printf("%.0f steps/s, biggest is %d%% of a notch\n", steps / 1.5, biggest * 100 / 120);
}


static int count_keys(int code, double since, double *first)
{
    int count = 0;

    for (int i=0; i < event_count; i++)
    {
        if (events[i].type != EV_KEY || events[i].value != 1)
            continue;

        if (events[i].code != code)
            return -1;      // some other key

        if (count++ == 0)
            *first = event_time(&events[i]) - since;
    }

    return count;
}


static void test_flicks(void)
{
    double start, first = 0;
    int count;

    axis(ABS_Z, 255);       // hold L2
    collect(300, -1, 0);

    event_count = 0;
    axis(ABS_X, 32767);
    collect(70, -1, 0);
    start = now();
    axis(ABS_X, 0);
    collect(300, -1, 0);
    count = count_keys(KEY_RIGHT, start, &first);
    check(count == 1 && first < 0.080, "flick right");
    printf("%d arrow, %.0f ms after letting go\n", count, first * 1000);

    event_count = 0;
    first = 0;
    start = now();
    axis(ABS_X, -32768);
    collect(1000, -1, 0);
    axis(ABS_X, 0);
    collect(200, -1, 0);
    count = count_keys(KEY_LEFT, start, &first);
    check(count >= 6 && count <= 10 && first > 0.550 && first < 0.700, "flick left, held 1 s");
    printf("%d arrows, first after %.0f ms\n", count, first * 1000);

    axis(ABS_Z, 0);
    collect(100, -1, 0);
}


int main(int argc, char *argv[])
{
    static char before[512][32];

    if (argc < 3)
        return 2;

    if (!pad_create())
    {
        perror("virtual controller (/dev/uinput)");
        return 2;
    }

    usleep(400000);
    int before_count = list_devices(before, 512);

    pid_t child = fork();
    if (child == 0)
    {
        int null = open("/dev/null", O_RDWR);
        dup2(null, STDOUT_FILENO);
        dup2(null, STDERR_FILENO);
        setenv("SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT", PAD_ONLY, 1);
        setenv("SDL_JOYSTICK_HIDAPI", "0", 1);
        execl(argv[1], argv[1], "-c", argv[2], (char *)NULL);
        _exit(127);
    }

    if (grab_output(before, before_count))
    {
        usleep(1800000);    // let it find the controller
        test_mouse(25);
        test_mouse(100);
        test_scroll();
        test_flicks();
    }
    else
    {
        puts("FAIL  could not grab the output of gptokeyb2");
        failed++;
    }

    kill(child, SIGTERM);
    usleep(300000);
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    ioctl(pad, UI_DEV_DESTROY);

    return failed > 0;
}
