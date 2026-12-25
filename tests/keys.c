/* Plays button and stick moves through the real input code and prints the keys
 * it would send. Creates no devices, so it is safe while gptokeyb2 is running.
 *
 *   keys <config.ini> <step>...
 *
 *   +a -a =a     press, release, tap a button (names as in the config)
 *   L:rdc R:u    move a stick: r, l, u, d = full push, c = center
 *   R=12000      right stick up/down by value (-32768 = up, 32767 = down)
 *   w60          wait 60 ms
 *
 * Output: "A" = tapped, "A+" = pressed, "A-" = released, "HELD:A" = still down
 * at the end.
 */
#define _GNU_SOURCE
#include <sys/mman.h>
#include "gptokeyb2.h"

extern gptokeyb_config *config_stack[];

#define FULL_PUSH 32000


static int find_btn(const char *name)
{
    const button_match *button = find_button(name);

    if (button == NULL)
    {
        fprintf(stderr, "unknown button '%s'\n", name);
        exit(2);
    }

    return button->gbtn;
}


static void press(const char *name, bool pressed)
{
    update_button(find_btn(name), pressed);
    state_update();
}


static void move_stick(bool right, int x, int y)
{
    if (right)
    {
        current_state.current_right_analog_x = x;
        current_state.current_right_analog_y = y;
    }
    else
    {
        current_state.current_left_analog_x = x;
        current_state.current_left_analog_y = y;
    }

    state_update();
}


static void play(const char *step)
{
    if (step[0] == '+' || step[0] == '-')
    {
        press(step + 1, step[0] == '+');
    }
    else if (step[0] == '=')
    {
        press(step + 1, true);
        press(step + 1, false);
    }
    else if (step[0] == 'w')
    {
        Uint32 end = SDL_GetTicks() + atoi(step + 1);

        while (!SDL_TICKS_PASSED(SDL_GetTicks(), end))
        {
            SDL_Delay(5);
            state_update();
        }
    }
    else if (strncmp(step, "R=", 2) == 0)
    {
        move_stick(true, 0, atoi(step + 2));
    }
    else if ((step[0] == 'L' || step[0] == 'R') && step[1] == ':')
    {
        for (const char *c = step + 2; *c != '\0'; c++)
            move_stick(step[0] == 'R',
                (*c == 'r') ? FULL_PUSH : (*c == 'l') ? -FULL_PUSH : 0,
                (*c == 'd') ? FULL_PUSH : (*c == 'u') ? -FULL_PUSH : 0);
    }
    else
    {
        fprintf(stderr, "unknown step '%s'\n", step);
        exit(2);
    }
}


static void print_events(int out)
{
    static bool held[KEY_MAX + 1];
    struct input_event ev;
    int down = -1;      // pressed, not printed yet: a release makes it a tap
    int wheel = 0;

    lseek(kb_uinp_fd, 0, SEEK_SET);

    while (read(kb_uinp_fd, &ev, sizeof(ev)) == sizeof(ev))
    {
        if (ev.type == EV_REL && ev.code == REL_WHEEL_HI_RES)
        {
            if (wheel != (ev.value > 0 ? 1 : -1))
                dprintf(out, "WHEEL_%s ", ev.value > 0 ? "UP" : "DOWN");

            wheel = (ev.value > 0 ? 1 : -1);
        }

        if (ev.type != EV_KEY)
            continue;

        // KEY_A -> A, BTN_LEFT -> LEFT
        const char *name = libevdev_event_code_get_name(EV_KEY, ev.code) + 4;
        held[ev.code] = (ev.value != 0);
        wheel = 0;

        if (down == ev.code && ev.value == 0)
        {
            dprintf(out, "%s ", name);
            down = -1;
            continue;
        }

        if (down >= 0)
            dprintf(out, "%s+ ", libevdev_event_code_get_name(EV_KEY, down) + 4);

        down = (ev.value != 0) ? ev.code : -1;

        if (ev.value == 0)
            dprintf(out, "%s- ", name);
    }

    if (down >= 0)
        dprintf(out, "%s+ ", libevdev_event_code_get_name(EV_KEY, down) + 4);

    for (int code=0; code <= KEY_MAX; code++)
    {
        if (held[code])
            dprintf(out, "HELD:%s ", libevdev_event_code_get_name(EV_KEY, code) + 4);
    }

    dprintf(out, "\n");
}


int main(int argc, char *argv[])
{
    if (argc < 2)
        return 2;

    // the input code logs to stdout, keep that apart from the result
    int out = dup(STDOUT_FILENO);
    if (freopen("/dev/null", "w", stdout) == NULL)
        return 2;

    string_init();
    state_init();
    config_init();
    input_init();

    if (config_load(argv[1], false))
        return 2;

    config_stack[0] = config_find("controls");
    config_finalise();
    kb_uinp_fd = memfd_create("keys", 0);
    state_change_update();
    state_update();

    for (int i=2; i < argc; i++)
        play(argv[i]);

    print_events(out);
    return 0;
}
