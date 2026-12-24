// moonshift-cli: setter/getter only. Links libobjc and libSystem.
// The interactive slider is moonshift-ui (pure C, about 1008 KB).
// This process loads CoreBrightness, does one job, and exits.
#import <objc/runtime.h>
#import <objc/message.h>
#import <dlfcn.h>
#import <stdint.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>

typedef struct {
    uint8_t active;
    uint8_t enabled;
    uint8_t rest[126];
} CBStatus;

static id gClient = nil;

static BOOL LoadClient(void) {
    if (gClient != nil) return YES;
    void *handle = dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY);
    if (handle == NULL) return NO;
    Class cls = objc_getClass("CBBlueLightClient");
    if (cls == Nil) return NO;
    id obj = ((id (*)(id, SEL))objc_msgSend)((id)cls, @selector(alloc));
    gClient = ((id (*)(id, SEL))objc_msgSend)(obj, @selector(init));
    return gClient != nil;
}

static BOOL GetState(BOOL *enabled, int *percent) {
    if (!LoadClient()) return NO;
    CBStatus status;
    memset(&status, 0, sizeof(status));
    BOOL ok1 = ((BOOL (*)(id, SEL, void *))objc_msgSend)(gClient, @selector(getBlueLightStatus:), &status);
    float strength = 0.0f;
    BOOL ok2 = ((BOOL (*)(id, SEL, float *))objc_msgSend)(gClient, @selector(getStrength:), &strength);
    if (!ok1 || !ok2) return NO;
    if (strength < 0.0f) strength = 0.0f;
    if (strength > 1.0f) strength = 1.0f;
    *enabled = status.enabled != 0;
    *percent = (int)(strength * 100.0f + 0.5f);
    return YES;
}

static BOOL ApplyPercent(int percent) {
    if (!LoadClient()) return NO;
    if (percent <= 0) {
        return ((BOOL (*)(id, SEL, BOOL))objc_msgSend)(gClient, @selector(setEnabled:), NO);
    }
    if (percent > 100) percent = 100;
    BOOL ok = ((BOOL (*)(id, SEL, float, BOOL))objc_msgSend)(gClient, @selector(setStrength:commit:), (float)percent / 100.0f, YES);
    ok = ((BOOL (*)(id, SEL, BOOL))objc_msgSend)(gClient, @selector(setEnabled:), YES) && ok;
    return ok;
}

static void PrintUsage(void) {
    puts("moonshift-cli - Night Shift setter, exits at once\n\n"
         "  moonshift-cli --get          print strength percent, or \"off\"\n"
         "  moonshift-cli --get-percent  print strength percent always (for moonshift-ui)\n"
         "  moonshift-cli --set 0-100    set strength (0 turns Night Shift off)\n"
         "  moonshift-cli --on | --off   enable or disable Night Shift\n"
         "  moonshift-cli --help         show this text\n\n"
         "For the slider, run moonshift-ui.");
}

int main(int argc, const char *argv[]) {
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        PrintUsage();
        return 0;
    }
    if (argc == 2 && (strcmp(argv[1], "--get") == 0 || strcmp(argv[1], "--get-percent") == 0)) {
        BOOL enabled = NO;
        int percent = 0;
        if (!GetState(&enabled, &percent)) {
            fprintf(stderr, "error: cannot read Night Shift state\n");
            return 1;
        }
        if (enabled || strcmp(argv[1], "--get-percent") == 0) printf("%d\n", percent);
        else puts("off");
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "--set") == 0) {
        char *end = NULL;
        long v = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || v < 0 || v > 100) {
            fprintf(stderr, "error: --set needs a value from 0 to 100\n");
            return 2;
        }
        if (!ApplyPercent((int)v)) {
            fprintf(stderr, "error: cannot set Night Shift strength\n");
            return 1;
        }
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--on") == 0) {
        if (!LoadClient() || !((BOOL (*)(id, SEL, BOOL))objc_msgSend)(gClient, @selector(setEnabled:), YES)) {
            fprintf(stderr, "error: cannot enable Night Shift\n");
            return 1;
        }
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--off") == 0) {
        return ApplyPercent(0) ? 0 : 1;
    }
    PrintUsage();
    return 2;
}
