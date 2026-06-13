#include "config.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <errno.h>

void config_defaults(Config *cfg) {
    cfg->min_green_sec = 5;
    cfg->first_ns_green_sec = 20;
    cfg->yellow_sec = 2;
    cfg->all_red_sec = 1;
    cfg->ped_crossing_sec = 15;
    cfg->ped_clearance_sec = 3;     /* NEW: pedestrian clearance buffer */
    cfg->max_wait_sec = 60;
    cfg->emergency_response_sec = 10;
}

static void trim_whitespace(char *str) {
    int len = strlen(str);
    while (len > 0 && isspace((unsigned char)str[len - 1])) {
        str[--len] = '\0';
    }
    int start = 0;
    while (str[start] && isspace((unsigned char)str[start])) {
        start++;
    }
    if (start > 0) {
        memmove(str, str + start, len - start + 1);
    }
}

/* Returns 1 if string is a valid non-negative integer, 0 otherwise. */
static int is_valid_positive_int(const char *s) {
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
    }
    return 1;
}

/* Apply a single key=value pair to cfg with validation.
 * Returns 1 if applied, 0 if rejected (key unknown or value invalid). */
static int apply_kv(Config *cfg, const char *key, const char *val) {
    if (!is_valid_positive_int(val)) {
        fprintf(stderr, "Config WARNING: '%s' has invalid value '%s' (must be a non-negative integer), ignoring\n",
                key, val);
        return 0;
    }
    int v = atoi(val);
    if (v <= 0) {
        fprintf(stderr, "Config WARNING: '%s' must be > 0 (got %d), ignoring\n", key, v);
        return 0;
    }

    if      (strcmp(key, "min_green_sec") == 0)          cfg->min_green_sec = v;
    else if (strcmp(key, "first_ns_green_sec") == 0)     cfg->first_ns_green_sec = v;
    else if (strcmp(key, "yellow_sec") == 0)             cfg->yellow_sec = v;
    else if (strcmp(key, "all_red_sec") == 0)            cfg->all_red_sec = v;
    else if (strcmp(key, "ped_crossing_sec") == 0)       cfg->ped_crossing_sec = v;
    else if (strcmp(key, "ped_clearance_sec") == 0)      cfg->ped_clearance_sec = v;  /* NEW */
    else if (strcmp(key, "max_wait_sec") == 0)           cfg->max_wait_sec = v;
    else if (strcmp(key, "emergency_response_sec") == 0) cfg->emergency_response_sec = v;
    else {
        fprintf(stderr, "Config WARNING: unknown key '%s', ignoring\n", key);
        return 0;
    }
    return 1;
}

int config_load(const char *path, Config *cfg) {
    config_defaults(cfg);

    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "Config WARNING: cannot open '%s' (%s) - using all defaults\n",
                path, strerror(errno));
        return 0;
    }

    char line[256];
    int linenum = 0;
    while (fgets(line, sizeof(line), fp)) {
        linenum++;

        /* Strip inline comments starting with '#' */
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';

        /* Trim and skip empty lines */
        trim_whitespace(line);
        if (line[0] == '\0') continue;

        char *eq = strchr(line, '=');
        if (!eq) {
            fprintf(stderr, "Config WARNING: line %d malformed (no '='), ignoring: %s\n",
                    linenum, line);
            continue;
        }

        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim_whitespace(key);
        trim_whitespace(val);

        if (key[0] == '\0') {
            fprintf(stderr, "Config WARNING: line %d has empty key, ignoring\n", linenum);
            continue;
        }
        if (val[0] == '\0') {
            fprintf(stderr, "Config WARNING: line %d has empty value for '%s', ignoring\n",
                    linenum, key);
            continue;
        }

        apply_kv(cfg, key, val);
    }

    fclose(fp);
    return 1;
}

void config_print(const Config *cfg) {
    printf("=== Config ===\n");
    printf("min_green_sec          = %d\n", cfg->min_green_sec);
    printf("first_ns_green_sec     = %d\n", cfg->first_ns_green_sec);
    printf("yellow_sec             = %d\n", cfg->yellow_sec);
    printf("all_red_sec            = %d\n", cfg->all_red_sec);
    printf("ped_crossing_sec       = %d\n", cfg->ped_crossing_sec);
    printf("ped_clearance_sec      = %d\n", cfg->ped_clearance_sec);  /* NEW */
    printf("max_wait_sec           = %d\n", cfg->max_wait_sec);
    printf("emergency_response_sec = %d\n", cfg->emergency_response_sec);
}