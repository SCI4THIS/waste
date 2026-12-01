#ifndef JAVA_EXIT_SCOPE_H
#define JAVA_EXIT_SCOPE_H
struct exit_scope_probe {
    unsigned cxx_calls, plain_calls, completed, ready, release, order;
    unsigned home_destroyed, provider_destroyed;
    unsigned termination_mode;
    void *home;
    int nested_status;
    int (*again)(void (*)(void *), void *);
};
#endif
