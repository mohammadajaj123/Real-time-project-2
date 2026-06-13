#ifndef __CONFIG_H_
#define __CONFIG_H_

typedef struct {
    int min_green_sec;
    int first_ns_green_sec;     /* duration of the FIRST North-South phase only */
    int yellow_sec;
    int all_red_sec;
    int ped_crossing_sec;
    int ped_clearance_sec;      
    int max_wait_sec;
    int emergency_response_sec;
} Config;

int config_load(const char *path, Config *cfg);
void config_defaults(Config *cfg);
void config_print(const Config *cfg);

#endif