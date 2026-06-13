#include "graphics.h"
#include "ipc_util.h"
#include <GL/glut.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern int g_sem_id;   /* inherited from main */

/* ============================================================
 *  WORLD LAYOUT (top-down view, +y is north, +x is east)
 *
 *  Window 1000x1000.  Intersection center at (500, 500).
 *  Each road is 200 wide (half-width 100), with 4 lanes:
 *    2 lanes in each direction, each lane 50 wide.
 *
 *  Right-hand driving (US convention):
 *    Northbound  : on EAST half (x > 500), lanes at x=525 (LT) and x=575 (SR)
 *    Southbound  : on WEST half (x < 500), lanes at x=475 (LT) and x=425 (SR)
 *    Eastbound   : on SOUTH half (y < 500), lanes at y=475 (LT) and y=425 (SR)
 *    Westbound   : on NORTH half (y > 500), lanes at y=525 (LT) and y=575 (SR)
 *
 *  Stop lines (cars stop with their front bumper AT this line):
 *    Northbound : y = 400
 *    Southbound : y = 600
 *    Eastbound  : x = 400
 *    Westbound  : x = 600
 * ============================================================ */

#define WIN_W       1000
#define WIN_H       1000
#define CX          500.0f
#define CY          500.0f
#define ROAD_HW     100.0f          /* road half-width */
#define LANE_W      50.0f           /* width of one lane */

/* Lane center offsets from road centerline */
#define LANE_LT_OFF 25.0f           /* left-turn lane: 0.5 * LANE_W from center */
#define LANE_SR_OFF 75.0f           /* straight/right lane: 1.5 * LANE_W from center */

/* Stop-line distance from intersection center.
 * Must be > ROAD_HW (100) so the stop line sits OUTSIDE the intersection,
 * BEHIND the pedestrian crosswalk.  Layout from a northbound driver's view
 * (driver approaches from y < 400, the road increases northward):
 *
 *     y << 370   open road / approaching cars
 *     y = 370    STOP LINE   <-- cars stop here (front bumper)
 *     y = 372..400  pedestrian crosswalk (zebra PED_SOUTH)
 *     y = 400    intersection south edge
 *     y = 400..600  inside intersection
 *
 * Cars stop with their front bumper at the stop line, BEFORE the crosswalk,
 * so pedestrians cross safely IN FRONT of stopped vehicles. */
#define STOPLINE    130.0f
#define CW_DEPTH     28.0f          /* visual depth of zebra-stripe crosswalk */

/* Car geometry */
#define CAR_LEN     22.0f
#define CAR_W       14.0f
#define CAR_GAP     6.0f
#define CAR_SPEED   1.8f

#define MAX_CARS    12              /* per direction */

/* ============================================================
 *  Per-car state (local to graphics process)
 * ============================================================ */
typedef enum {
    MOVE_STRAIGHT = 0,
    MOVE_LEFT,
    MOVE_RIGHT
} MoveIntent;

typedef struct {
    int        active;
    float      x, y;
    MoveIntent intent;          /* STRAIGHT, LEFT, or RIGHT */
    int        in_box;          /* committed: front bumper crossed stop line on green */
    int        turn_started;    /* started the arc */
    int        turn_done;       /* finished the arc */
    float      ang;             /* current arc angle 0..pi/2 */
    int        yielding;        /* 1 = waiting for pedestrian on target crosswalk */
    float      r, g, b;         /* color */
    int        is_emergency;    /* drawn as an ambulance */
} Car;

static Car cars[NUM_DIRS][MAX_CARS];

static IntersectionState *g_state = NULL;
static int g_win_w = WIN_W, g_win_h = WIN_H;
static long frame = 0;
static long last_spawn[NUM_DIRS] = {0, 0, 0, 0};

/* ============================================================
 *  Emergency vehicle tracking (for the info panel).
 *  The emergency vehicle is just a normal Car flagged is_emergency.
 * ============================================================ */
typedef enum {
    EV_NONE = 0,
    EV_APPROACHING,
    EV_CROSSING,
    EV_COMPLETED
} EmergencyStatus;

static int  g_prev_emergency = 0;       /* emergency_active last frame */
static int  g_emg_dir = -1;             /* travel direction */
static int  g_emg_idx = -1;             /* slot in cars[g_emg_dir] */
static EmergencyStatus g_emg_status = EV_NONE;
static long g_emg_completed_frame = 0;

/* ============================================================
 *  Lane / signal lookup
 * ============================================================ */

/* Returns the perpendicular coordinate of the lane center.
 *   MOVE_LEFT     → uses inner LT lane
 *   MOVE_STRAIGHT → uses outer SR lane
 *   MOVE_RIGHT    → uses outer SR lane (right turns share the SR lane in US convention)
 */
static float lane_coord(int dir, MoveIntent intent) {
    float off = (intent == MOVE_LEFT) ? LANE_LT_OFF : LANE_SR_OFF;
    switch (dir) {
        case DIR_NORTH: return CX + off;   /* east half */
        case DIR_SOUTH: return CX - off;   /* west half */
        case DIR_EAST:  return CY - off;   /* south half */
        case DIR_WEST:  return CY + off;   /* north half */
    }
    return CX;
}

/* Vehicle signal that controls this lane.
 * MOVE_LEFT  -> LT signal
 * Otherwise  -> SR signal (right-turners are also controlled by SR + condition checks)
 */
static SignalID lane_signal(int dir, MoveIntent intent) {
    if (intent == MOVE_LEFT) {
        if (dir == DIR_NORTH) return SIGNAL_N_LT;
        if (dir == DIR_SOUTH) return SIGNAL_S_LT;
        if (dir == DIR_EAST)  return SIGNAL_E_LT;
        return SIGNAL_W_LT;
    }
    if (dir == DIR_NORTH) return SIGNAL_N_SR;
    if (dir == DIR_SOUTH) return SIGNAL_S_SR;
    if (dir == DIR_EAST)  return SIGNAL_E_SR;
    return SIGNAL_W_SR;
}

/* ============================================================
 *  Drawing primitives
 * ============================================================ */

static void rect(float cx, float cy, float w, float h, float r, float g, float b) {
    glColor3f(r, g, b);
    glBegin(GL_QUADS);
    glVertex2f(cx - w/2, cy - h/2);
    glVertex2f(cx + w/2, cy - h/2);
    glVertex2f(cx + w/2, cy + h/2);
    glVertex2f(cx - w/2, cy + h/2);
    glEnd();
}

static void disc(float cx, float cy, float r, float cr, float cg, float cb) {
    glColor3f(cr, cg, cb);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy);
    for (int i = 0; i <= 24; i++) {
        float a = 2.0f * 3.14159265f * i / 24.0f;
        glVertex2f(cx + r * cosf(a), cy + r * sinf(a));
    }
    glEnd();
}

static void text_at(float x, float y, const char *s, void *font) {
    glRasterPos2f(x, y);
    for (const char *p = s; *p; p++) glutBitmapCharacter(font, *p);
}

/* ============================================================
 *  Roads, lane markings, stop lines, crossings
 * ============================================================ */

static void draw_roads(void) {
    /* Asphalt */
    rect(CX, CY, WIN_W, ROAD_HW * 2, 0.18f, 0.18f, 0.20f);   /* horizontal */
    rect(CX, CY, ROAD_HW * 2, WIN_H, 0.18f, 0.18f, 0.20f);   /* vertical */

    /* Solid yellow centerlines (skip inside intersection) */
    glColor3f(0.95f, 0.80f, 0.10f);
    glLineWidth(3.0f);
    glBegin(GL_LINES);
    /* Vertical road centerline */
    glVertex2f(CX, 0);              glVertex2f(CX, CY - ROAD_HW);
    glVertex2f(CX, CY + ROAD_HW);   glVertex2f(CX, WIN_H);
    /* Horizontal road centerline */
    glVertex2f(0, CY);              glVertex2f(CX - ROAD_HW, CY);
    glVertex2f(CX + ROAD_HW, CY);   glVertex2f(WIN_W, CY);
    glEnd();

    /* White dashed lane dividers between SR lane and LT lane */
    glColor3f(0.85f, 0.85f, 0.85f);
    glLineWidth(1.5f);
    glBegin(GL_LINES);
    /* Northbound: divider between LT (x=525) and SR (x=575) lanes */
    for (int y = 0; y < CY - ROAD_HW; y += 18) {
        glVertex2f(CX + LANE_W, y);
        glVertex2f(CX + LANE_W, y + 10);
    }
    for (int y = (int)(CY + ROAD_HW); y < WIN_H; y += 18) {
        glVertex2f(CX + LANE_W, y);
        glVertex2f(CX + LANE_W, y + 10);
    }
    /* Southbound divider */
    for (int y = 0; y < CY - ROAD_HW; y += 18) {
        glVertex2f(CX - LANE_W, y);
        glVertex2f(CX - LANE_W, y + 10);
    }
    for (int y = (int)(CY + ROAD_HW); y < WIN_H; y += 18) {
        glVertex2f(CX - LANE_W, y);
        glVertex2f(CX - LANE_W, y + 10);
    }
    /* Eastbound divider */
    for (int x = 0; x < CX - ROAD_HW; x += 18) {
        glVertex2f(x, CY - LANE_W);  glVertex2f(x + 10, CY - LANE_W);
    }
    for (int x = (int)(CX + ROAD_HW); x < WIN_W; x += 18) {
        glVertex2f(x, CY - LANE_W);  glVertex2f(x + 10, CY - LANE_W);
    }
    /* Westbound divider */
    for (int x = 0; x < CX - ROAD_HW; x += 18) {
        glVertex2f(x, CY + LANE_W);  glVertex2f(x + 10, CY + LANE_W);
    }
    for (int x = (int)(CX + ROAD_HW); x < WIN_W; x += 18) {
        glVertex2f(x, CY + LANE_W);  glVertex2f(x + 10, CY + LANE_W);
    }
    glEnd();

    /* Solid white stop lines (full approach width = both lanes for that direction) */
    glColor3f(1.0f, 1.0f, 1.0f);
    glLineWidth(5.0f);
    glBegin(GL_LINES);
    /* Northbound (cars going UP stop here) - across both lanes on east half */
    glVertex2f(CX,            CY - STOPLINE);
    glVertex2f(CX + ROAD_HW,  CY - STOPLINE);
    /* Southbound stop line - across west half */
    glVertex2f(CX - ROAD_HW,  CY + STOPLINE);
    glVertex2f(CX,            CY + STOPLINE);
    /* Eastbound stop line - across south half */
    glVertex2f(CX - STOPLINE, CY - ROAD_HW);
    glVertex2f(CX - STOPLINE, CY);
    /* Westbound stop line - across north half */
    glVertex2f(CX + STOPLINE, CY);
    glVertex2f(CX + STOPLINE, CY + ROAD_HW);
    glEnd();
    glLineWidth(1.0f);

    /* Zebra-stripe pedestrian crossings, spanning the FULL road width.
     * Road is 2*ROAD_HW = 200 px wide.  Stripe period = 14 px (10 stripe + 4 gap),
     * 14 stripes fill the road completely. */
    glColor3f(0.95f, 0.95f, 0.95f);
    for (int i = 0; i < 14; i++) {
        float off = i * 14.0f + 3.0f;   /* center of each stripe, leaving 2px margin */
        /* South side crossing (below intersection) */
        rect(CX - ROAD_HW + off, CY - ROAD_HW - 14, 10, 14, 0.95f, 0.95f, 0.95f);
        /* North side */
        rect(CX - ROAD_HW + off, CY + ROAD_HW + 14, 10, 14, 0.95f, 0.95f, 0.95f);
        /* East side (oriented horizontally — stripes stack along Y) */
        rect(CX + ROAD_HW + 14, CY - ROAD_HW + off, 14, 10, 0.95f, 0.95f, 0.95f);
        /* West side */
        rect(CX - ROAD_HW - 14, CY - ROAD_HW + off, 14, 10, 0.95f, 0.95f, 0.95f);
    }

    /* If pedestrian crossing is active, glow yellow */
    if (g_state->ped_crossing_active) {
        glColor4f(1.0f, 1.0f, 0.3f, 0.35f);
        glBegin(GL_QUADS);
        glVertex2f(CX - ROAD_HW, CY - ROAD_HW - 28);
        glVertex2f(CX + ROAD_HW, CY - ROAD_HW - 28);
        glVertex2f(CX + ROAD_HW, CY - ROAD_HW);
        glVertex2f(CX - ROAD_HW, CY - ROAD_HW);

        glVertex2f(CX - ROAD_HW, CY + ROAD_HW);
        glVertex2f(CX + ROAD_HW, CY + ROAD_HW);
        glVertex2f(CX + ROAD_HW, CY + ROAD_HW + 28);
        glVertex2f(CX - ROAD_HW, CY + ROAD_HW + 28);
        glEnd();
    }
}

/* ============================================================
 *  Traffic signal housings
 * ============================================================ */

/* Signal positions: a signal-pair for each direction, placed on the FAR side
 * of the intersection (visible to the approaching driver), aligned with the
 * lanes they control. */
static const float signal_pos[NUM_SIGNALS][2] = {
    /* N_SR */ { CX + LANE_SR_OFF, CY + ROAD_HW + 30 },   /* above SR lane */
    /* N_LT */ { CX + LANE_LT_OFF, CY + ROAD_HW + 30 },   /* above LT lane */
    /* S_SR */ { CX - LANE_SR_OFF, CY - ROAD_HW - 30 },
    /* S_LT */ { CX - LANE_LT_OFF, CY - ROAD_HW - 30 },
    /* E_SR */ { CX + ROAD_HW + 30, CY - LANE_SR_OFF },
    /* E_LT */ { CX + ROAD_HW + 30, CY - LANE_LT_OFF },
    /* W_SR */ { CX - ROAD_HW - 30, CY + LANE_SR_OFF },
    /* W_LT */ { CX - ROAD_HW - 30, CY + LANE_LT_OFF },
};

static void draw_signal(SignalID s) {
    float cx = signal_pos[s][0];
    float cy = signal_pos[s][1];
    LightState ls = g_state->signal_state[s];

    /* Housing (dark box) */
    rect(cx, cy, 26, 26, 0.05f, 0.05f, 0.05f);

    /* Bulb */
    float r = 0.30f, g = 0.30f, b = 0.30f;
    if (ls == RED)    { r = 0.95f; g = 0.10f; b = 0.10f; }
    if (ls == YELLOW) { r = 1.00f; g = 0.85f; b = 0.05f; }
    if (ls == GREEN)  { r = 0.10f; g = 0.95f; b = 0.20f; }
    disc(cx, cy, 9.0f, r, g, b);

    /* Subtle outline */
    glColor3f(0.0f, 0.0f, 0.0f);
    glLineWidth(1.0f);
    glBegin(GL_LINE_LOOP);
    glVertex2f(cx - 13, cy - 13);
    glVertex2f(cx + 13, cy - 13);
    glVertex2f(cx + 13, cy + 13);
    glVertex2f(cx - 13, cy + 13);
    glEnd();

    /* Label */
    glColor3f(0.95f, 0.95f, 0.95f);
    text_at(cx - 12, cy - 24, signal_to_string(s), GLUT_BITMAP_HELVETICA_10);
}

static void draw_all_signals(void) {
    for (int i = 0; i < NUM_SIGNALS; i++) draw_signal(i);
}

/* ============================================================
 *  Cars
 * ============================================================ */

/* Draw one car at (cx, cy) with rotation rot_deg.
 * Rotation: 0 = facing north (up), 90 = facing west, etc. */
static void draw_one_car(float cx, float cy, float rot_deg, float r, float g, float b) {
    glPushMatrix();
    glTranslatef(cx, cy, 0);
    glRotatef(rot_deg, 0, 0, 1);

    /* Body */
    glColor3f(r, g, b);
    glBegin(GL_QUADS);
    glVertex2f(-CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2,  CAR_LEN/2);
    glVertex2f(-CAR_W/2,  CAR_LEN/2);
    glEnd();

    /* Windshield */
    glColor3f(0.10f, 0.20f, 0.35f);
    glBegin(GL_QUADS);
    glVertex2f(-CAR_W/2 + 2,  CAR_LEN/2 - 8);
    glVertex2f( CAR_W/2 - 2,  CAR_LEN/2 - 8);
    glVertex2f( CAR_W/2 - 2,  CAR_LEN/2 - 2);
    glVertex2f(-CAR_W/2 + 2,  CAR_LEN/2 - 2);
    glEnd();

    /* Rear window */
    glColor3f(0.10f, 0.20f, 0.35f);
    glBegin(GL_QUADS);
    glVertex2f(-CAR_W/2 + 2, -CAR_LEN/2 + 2);
    glVertex2f( CAR_W/2 - 2, -CAR_LEN/2 + 2);
    glVertex2f( CAR_W/2 - 2, -CAR_LEN/2 + 6);
    glVertex2f(-CAR_W/2 + 2, -CAR_LEN/2 + 6);
    glEnd();

    /* Outline */
    glColor3f(0, 0, 0);
    glLineWidth(1.0f);
    glBegin(GL_LINE_LOOP);
    glVertex2f(-CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2,  CAR_LEN/2);
    glVertex2f(-CAR_W/2,  CAR_LEN/2);
    glEnd();

    glPopMatrix();
}

/* Get default rotation for a car based on its travel direction.
 * In OpenGL, glRotatef positive = counter-clockwise.
 * Car body local +y = "front" (it's drawn with windshield at top of local space).
 * So a car facing north (+y world) needs 0 rotation.
 * Facing east (+x world) needs -90.
 * Facing south needs 180.
 * Facing west needs 90. */
static float dir_rotation(int dir) {
    switch (dir) {
        case DIR_NORTH: return 0.0f;
        case DIR_SOUTH: return 180.0f;
        case DIR_EAST:  return -90.0f;
        case DIR_WEST:  return 90.0f;
    }
    return 0.0f;
}

/* ambulance: white body, red cross, flashing beacons */
static void draw_ambulance(float cx, float cy, float rot_deg) {
    glPushMatrix();
    glTranslatef(cx, cy, 0);
    glRotatef(rot_deg, 0, 0, 1);

    /* White body */
    glColor3f(0.97f, 0.97f, 0.97f);
    glBegin(GL_QUADS);
    glVertex2f(-CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2,  CAR_LEN/2);
    glVertex2f(-CAR_W/2,  CAR_LEN/2);
    glEnd();

    /* red stripe */
    glColor3f(0.85f, 0.12f, 0.12f);
    glBegin(GL_QUADS);
    glVertex2f(-CAR_W/2, -CAR_LEN/2 + 4);
    glVertex2f( CAR_W/2, -CAR_LEN/2 + 4);
    glVertex2f( CAR_W/2, -CAR_LEN/2 + 8);
    glVertex2f(-CAR_W/2, -CAR_LEN/2 + 8);
    glEnd();

    /* roof cross */
    glColor3f(0.88f, 0.10f, 0.10f);
    glBegin(GL_QUADS);
    glVertex2f(-1.6f, -5.0f); glVertex2f( 1.6f, -5.0f);
    glVertex2f( 1.6f,  5.0f); glVertex2f(-1.6f,  5.0f);
    glVertex2f(-5.0f, -1.6f); glVertex2f( 5.0f, -1.6f);
    glVertex2f( 5.0f,  1.6f); glVertex2f(-5.0f,  1.6f);
    glEnd();

    /* Windshield */
    glColor3f(0.12f, 0.22f, 0.38f);
    glBegin(GL_QUADS);
    glVertex2f(-CAR_W/2 + 2,  CAR_LEN/2 - 7);
    glVertex2f( CAR_W/2 - 2,  CAR_LEN/2 - 7);
    glVertex2f( CAR_W/2 - 2,  CAR_LEN/2 - 2);
    glVertex2f(-CAR_W/2 + 2,  CAR_LEN/2 - 2);
    glEnd();

    /* flashing beacons */
    int on = (frame / 4) % 2;
    if (on) { disc(-3.6f, CAR_LEN/2 - 2.5f, 3.0f, 1.0f, 0.10f, 0.10f);
              disc( 3.6f, CAR_LEN/2 - 2.5f, 3.0f, 0.15f, 0.35f, 1.0f); }
    else    { disc(-3.6f, CAR_LEN/2 - 2.5f, 3.0f, 0.15f, 0.35f, 1.0f);
              disc( 3.6f, CAR_LEN/2 - 2.5f, 3.0f, 1.0f, 0.10f, 0.10f); }

    /* outline */
    glColor3f(0.65f, 0.0f, 0.0f);
    glLineWidth(2.0f);
    glBegin(GL_LINE_LOOP);
    glVertex2f(-CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2, -CAR_LEN/2);
    glVertex2f( CAR_W/2,  CAR_LEN/2);
    glVertex2f(-CAR_W/2,  CAR_LEN/2);
    glEnd();
    glLineWidth(1.0f);

    glPopMatrix();
}

/* translucent halo around the ambulance so it stands out */
static void draw_emergency_halo(float cx, float cy) {
    float pulse = 15.0f + 4.0f * sinf((float)frame * 0.25f);
    glColor4f(1.0f, 0.15f, 0.15f, 0.28f);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy);
    for (int k = 0; k <= 20; k++) {
        float a = 2.0f * 3.14159265f * k / 20.0f;
        glVertex2f(cx + pulse * cosf(a), cy + pulse * sinf(a));
    }
    glEnd();
}

static void draw_all_cars(void) {
    for (int d = 0; d < NUM_DIRS; d++) {
        for (int i = 0; i < MAX_CARS; i++) {
            if (!cars[d][i].active) continue;
            Car *c = &cars[d][i];
            float rot = dir_rotation(d);
            if (c->turn_started) {
                /* LEFT turn = counter-clockwise (+90 degrees over arc)
                 * RIGHT turn = clockwise (-90 degrees over arc) */
                float delta = (c->ang / 1.5708f) * 90.0f;
                if (c->intent == MOVE_RIGHT) delta = -delta;
                rot += delta;
            }
            if (c->is_emergency) {
                draw_emergency_halo(c->x, c->y);
                draw_ambulance(c->x, c->y, rot);
            } else {
                draw_one_car(c->x, c->y, rot, c->r, c->g, c->b);
            }

            /* Yielding indicator: small yellow triangle above the car */
            if (c->yielding) {
                glColor3f(1.0f, 0.85f, 0.10f);
                glBegin(GL_TRIANGLES);
                glVertex2f(c->x - 5, c->y + 18);
                glVertex2f(c->x + 5, c->y + 18);
                glVertex2f(c->x,     c->y + 26);
                glEnd();
            }
        }
    }
}

/* ============================================================
 *  Car spawn / update
 * ============================================================ */

static void spawn_car(int d) {
    /* Find empty slot */
    int slot = -1;
    for (int i = 0; i < MAX_CARS; i++) {
        if (!cars[d][i].active) { slot = i; break; }
    }
    if (slot < 0) return;

    /* Choose movement intent: 60% straight, 20% left, 20% right */
    int r100 = rand() % 100;
    MoveIntent intent;
    if      (r100 < 60) intent = MOVE_STRAIGHT;
    else if (r100 < 80) intent = MOVE_LEFT;
    else                intent = MOVE_RIGHT;

    float lane_perp = lane_coord(d, intent);

    /* Make sure spawn position is clear (no car too close in the same lane) */
    for (int i = 0; i < MAX_CARS; i++) {
        if (i == slot || !cars[d][i].active) continue;
        /* Same lane = either both LEFT (LT lane) or both non-LEFT (SR lane) */
        int self_uses_lt = (intent == MOVE_LEFT);
        int other_uses_lt = (cars[d][i].intent == MOVE_LEFT);
        if (self_uses_lt != other_uses_lt) continue;
        float dx = 0, dy = 0;
        switch (d) {
            case DIR_NORTH: dy = cars[d][i].y - (-CAR_LEN); dx = cars[d][i].x - lane_perp; break;
            case DIR_SOUTH: dy = (g_win_h + CAR_LEN) - cars[d][i].y; dx = cars[d][i].x - lane_perp; break;
            case DIR_EAST:  dx = cars[d][i].x - (-CAR_LEN); dy = cars[d][i].y - lane_perp; break;
            case DIR_WEST:  dx = (g_win_w + CAR_LEN) - cars[d][i].x; dy = cars[d][i].y - lane_perp; break;
        }
        if (fabsf(dy) < CAR_LEN + CAR_GAP && fabsf(dx) < 5) return;
    }

    Car *c = &cars[d][slot];
    c->active = 1;
    c->intent = intent;
    c->in_box = 0;
    c->turn_started = 0;
    c->turn_done = 0;
    c->ang = 0;
    c->yielding = 0;
    c->is_emergency = 0;

    /* Pick a random color */
    static const float palette[][3] = {
        {0.85f, 0.20f, 0.20f},  /* red */
        {0.20f, 0.50f, 0.85f},  /* blue */
        {0.90f, 0.90f, 0.90f},  /* white */
        {0.20f, 0.20f, 0.20f},  /* black */
        {0.85f, 0.55f, 0.10f},  /* orange */
        {0.50f, 0.50f, 0.55f},  /* grey */
        {0.15f, 0.55f, 0.20f},  /* green */
        {0.65f, 0.55f, 0.20f},  /* tan */
    };
    int p = rand() % 8;
    c->r = palette[p][0]; c->g = palette[p][1]; c->b = palette[p][2];

    /* Place car off-screen at the entry edge in its lane */
    switch (d) {
        case DIR_NORTH: c->x = lane_perp; c->y = -CAR_LEN; break;
        case DIR_SOUTH: c->x = lane_perp; c->y = g_win_h + CAR_LEN; break;
        case DIR_EAST:  c->y = lane_perp; c->x = -CAR_LEN; break;
        case DIR_WEST:  c->y = lane_perp; c->x = g_win_w + CAR_LEN; break;
    }
}

/* Return distance to nearest car ahead in the same lane that has NOT entered
 * the intersection box yet. Returns 1e9 if none. */
static float distance_to_car_ahead(int d, int self_idx) {
    Car *self = &cars[d][self_idx];
    float best = 1e9f;
    for (int i = 0; i < MAX_CARS; i++) {
        if (i == self_idx || !cars[d][i].active) continue;
        Car *o = &cars[d][i];
        /* Same lane = both LEFT or both non-LEFT */
        int self_lt = (self->intent == MOVE_LEFT);
        int other_lt = (o->intent == MOVE_LEFT);
        if (self_lt != other_lt) continue;
        if (o->in_box) continue;  /* in intersection, no longer "ahead in queue" */
        float dist = 1e9f;
        switch (d) {
            case DIR_NORTH: if (o->y > self->y) dist = o->y - self->y; break;
            case DIR_SOUTH: if (o->y < self->y) dist = self->y - o->y; break;
            case DIR_EAST:  if (o->x > self->x) dist = o->x - self->x; break;
            case DIR_WEST:  if (o->x < self->x) dist = self->x - o->x; break;
        }
        if (dist < best) best = dist;
    }
    return best;
}

/* Right-turn permission per FINAL spec Section 3.3 (SIMPLIFIED):
 *   A car turns right ONLY when its OWN STRAIGHT signal is GREEN.
 *   No "merging" condition. No pedestrian check.  Section 5 rules
 *   guarantee pedestrians are DONT_WALK during all STRAIGHT phases,
 *   so this single condition is safe by construction. */
static int right_turn_permitted(int d) {
    return can_turn_right((Direction)d, g_state);
}

static void update_cars(void) {
    for (int d = 0; d < NUM_DIRS; d++) {
        for (int i = 0; i < MAX_CARS; i++) {
            if (!cars[d][i].active) continue;
            Car *c = &cars[d][i];

            /* Signal state for this car's lane */
            SignalID sig = lane_signal(d, c->intent);
            LightState ls = g_state->signal_state[sig];

            /* Decide whether car is allowed to enter intersection based on intent */
            int can_go;
            if (c->intent == MOVE_RIGHT) {
                /* Right-turn permission: SR-lane signal OR right-turn-on-red conditions */
                can_go = right_turn_permitted(d);
                c->yielding = !can_go && !c->in_box;
            } else {
                can_go = (ls == GREEN);
                c->yielding = 0;
            }

            /* Decide max forward distance (limited by car ahead, or stop line if red) */
            float dist_ahead = distance_to_car_ahead(d, i);
            float max_move = CAR_SPEED;
            if (dist_ahead < CAR_LEN + CAR_GAP + CAR_SPEED) {
                max_move = dist_ahead - (CAR_LEN + CAR_GAP);
                if (max_move < 0) max_move = 0;
            }

            /* Stop-line constraint (only if not yet committed to intersection) */
            if (!c->in_box && !can_go) {
                float dist_to_line;
                switch (d) {
                    case DIR_NORTH: dist_to_line = (CY - STOPLINE - CAR_LEN/2) - c->y; break;
                    case DIR_SOUTH: dist_to_line = c->y - (CY + STOPLINE + CAR_LEN/2); break;
                    case DIR_EAST:  dist_to_line = (CX - STOPLINE - CAR_LEN/2) - c->x; break;
                    case DIR_WEST:  dist_to_line = c->x - (CX + STOPLINE + CAR_LEN/2); break;
                    default: dist_to_line = 1e9f;
                }
                if (dist_to_line < max_move) max_move = (dist_to_line > 0) ? dist_to_line : 0;
            }

            /* Move along travel direction */
            if (!c->turn_started) {
                switch (d) {
                    case DIR_NORTH: c->y += max_move; break;
                    case DIR_SOUTH: c->y -= max_move; break;
                    case DIR_EAST:  c->x += max_move; break;
                    case DIR_WEST:  c->x -= max_move; break;
                }
            }

            /* Detect crossing into intersection (commit to in_box) */
            if (!c->in_box) {
                int crossed = 0;
                switch (d) {
                    case DIR_NORTH: crossed = (c->y >= CY - STOPLINE - CAR_LEN/2); break;
                    case DIR_SOUTH: crossed = (c->y <= CY + STOPLINE + CAR_LEN/2); break;
                    case DIR_EAST:  crossed = (c->x >= CX - STOPLINE - CAR_LEN/2); break;
                    case DIR_WEST:  crossed = (c->x <= CX + STOPLINE + CAR_LEN/2); break;
                }
                if (crossed && can_go) c->in_box = 1;
            }

            /* ---- LEFT-TURN arc ---- (90deg counter-clockwise)
             * Arc parametric formulas below start at (lane_x, CY) or
             * (CY, lane_y), so the ready threshold is set so the car
             * naturally reaches the intersection center before the arc begins. */
            if (c->in_box && c->intent == MOVE_LEFT && !c->turn_done) {
                int ready = 0;
                switch (d) {
                    case DIR_NORTH: ready = (c->y >= CY); break;
                    case DIR_SOUTH: ready = (c->y <= CY); break;
                    case DIR_EAST:  ready = (c->x >= CX); break;
                    case DIR_WEST:  ready = (c->x <= CX); break;
                }
                if (ready) {
                    if (!c->turn_started) { c->turn_started = 1; c->ang = 0; }
                    c->ang += 0.04f;
                    if (c->ang >= 1.5708f) { c->ang = 1.5708f; c->turn_done = 1; }

                    switch (d) {
                        case DIR_NORTH: {
                            float sx = CX + LANE_LT_OFF, sy = CY;
                            float ex = CX - LANE_LT_OFF, ey = CY + LANE_SR_OFF;
                            c->x = ex + (sx - ex) * cosf(c->ang);
                            c->y = sy + (ey - sy) * sinf(c->ang);
                            break;
                        }
                        case DIR_SOUTH: {
                            float sx = CX - LANE_LT_OFF, sy = CY;
                            float ex = CX + LANE_LT_OFF, ey = CY - LANE_SR_OFF;
                            c->x = ex + (sx - ex) * cosf(c->ang);
                            c->y = sy + (ey - sy) * sinf(c->ang);
                            break;
                        }
                        case DIR_EAST: {
                            float sx = CX, sy = CY - LANE_LT_OFF;
                            float ex = CX + LANE_SR_OFF, ey = CY + LANE_LT_OFF;
                            c->x = sx + (ex - sx) * sinf(c->ang);
                            c->y = ey + (sy - ey) * cosf(c->ang);
                            break;
                        }
                        case DIR_WEST: {
                            float sx = CX, sy = CY + LANE_LT_OFF;
                            float ex = CX - LANE_SR_OFF, ey = CY - LANE_LT_OFF;
                            c->x = sx + (ex - sx) * sinf(c->ang);
                            c->y = ey + (sy - ey) * cosf(c->ang);
                            break;
                        }
                    }
                }
            }

            /* ---- RIGHT-TURN arc ---- (90deg clockwise, TIGHT corner)
             *
             * Real right turns hug the inside corner of the intersection.
             * Pivot at the appropriate corner; radius = ROAD_HW - LANE_SR_OFF
             * (the distance from the SR lane center to the road edge = 25 px).
             *
             *   N right: pivot (CX+ROAD_HW, CY-ROAD_HW)=(600,400) (SE corner)
             *            Start (575,400) -> End (600,425), heading east
             *   S right: pivot (CX-ROAD_HW, CY+ROAD_HW)=(400,600) (NW corner)
             *            Start (425,600) -> End (400,575), heading west
             *   E right: pivot (CX-ROAD_HW, CY-ROAD_HW)=(400,400) (SW corner)
             *            Start (400,425) -> End (425,400), heading south
             *   W right: pivot (CX+ROAD_HW, CY+ROAD_HW)=(600,600) (NE corner)
             *            Start (600,575) -> End (575,600), heading north
             *
             * The car begins the arc the moment it crosses the stop line.
             */
            if (c->in_box && c->intent == MOVE_RIGHT && !c->turn_done) {
                /* Right-turn arc starts at the intersection edge, NOT the stop
                 * line (which is now further out to leave room for the crosswalk). */
                int ready = 0;
                switch (d) {
                    case DIR_NORTH: ready = (c->y >= CY - ROAD_HW); break;  /* y >= 400 */
                    case DIR_SOUTH: ready = (c->y <= CY + ROAD_HW); break;  /* y <= 600 */
                    case DIR_EAST:  ready = (c->x >= CX - ROAD_HW); break;  /* x >= 400 */
                    case DIR_WEST:  ready = (c->x <= CX + ROAD_HW); break;  /* x <= 600 */
                }
                if (ready) {
                    if (!c->turn_started) { c->turn_started = 1; c->ang = 0; }
                    c->ang += 0.08f;   /* tight, faster arc (radius 25) */
                    if (c->ang >= 1.5708f) { c->ang = 1.5708f; c->turn_done = 1; }

                    float r = ROAD_HW - LANE_SR_OFF;   /* 25 */
                    switch (d) {
                        case DIR_NORTH: {
                            float px = CX + ROAD_HW, py = CY - ROAD_HW;  /* (600,400) */
                            c->x = px - r * cosf(c->ang);
                            c->y = py + r * sinf(c->ang);
                            break;
                        }
                        case DIR_SOUTH: {
                            float px = CX - ROAD_HW, py = CY + ROAD_HW;  /* (400,600) */
                            c->x = px + r * cosf(c->ang);
                            c->y = py - r * sinf(c->ang);
                            break;
                        }
                        case DIR_EAST: {
                            float px = CX - ROAD_HW, py = CY - ROAD_HW;  /* (400,400) */
                            c->x = px + r * sinf(c->ang);
                            c->y = py + r * cosf(c->ang);
                            break;
                        }
                        case DIR_WEST: {
                            float px = CX + ROAD_HW, py = CY + ROAD_HW;  /* (600,600) */
                            c->x = px - r * sinf(c->ang);
                            c->y = py - r * cosf(c->ang);
                            break;
                        }
                    }
                }
            }

            /* After turn complete, continue moving in new direction */
            if (c->turn_done) {
                if (c->intent == MOVE_LEFT) {
                    switch (d) {
                        case DIR_NORTH: c->x -= CAR_SPEED; break;  /* heading west */
                        case DIR_SOUTH: c->x += CAR_SPEED; break;  /* heading east */
                        case DIR_EAST:  c->y += CAR_SPEED; break;  /* heading north */
                        case DIR_WEST:  c->y -= CAR_SPEED; break;  /* heading south */
                    }
                } else if (c->intent == MOVE_RIGHT) {
                    /* Post-turn directions (using +y=up, +x=right convention):
                     *   N right -> heads EAST  (+x)
                     *   S right -> heads WEST  (-x)
                     *   E right -> heads SOUTH (-y)
                     *   W right -> heads NORTH (+y)
                     */
                    switch (d) {
                        case DIR_NORTH: c->x += CAR_SPEED; break;
                        case DIR_SOUTH: c->x -= CAR_SPEED; break;
                        case DIR_EAST:  c->y -= CAR_SPEED; break;
                        case DIR_WEST:  c->y += CAR_SPEED; break;
                    }
                }
            }

            /* Despawn when off-screen */
            if (c->x < -40 || c->x > g_win_w + 40 ||
                c->y < -40 || c->y > g_win_h + 40) {
                c->active = 0;
            }
        }
    }
}

static void maybe_spawn(void) {
    /* Spawn rate per direction depends on vehicle_count in shared memory */
    for (int d = 0; d < NUM_DIRS; d++) {
        int vc = g_state->vehicle_count[d];
        /* Base interval 80 frames (~3.2s @25fps). More vehicles waiting -> spawn faster.
         * Min interval clamped to 35 frames (~1.4s). */
        long interval = 80 - (vc * 4);
        if (interval < 35) interval = 35;

        if (frame - last_spawn[d] >= interval) {
            spawn_car(d);
            last_spawn[d] = frame;
        }
    }
}

/* ============================================================
 *  Emergency vehicle: spawn, tracking and demand feedback
 * ============================================================ */

/* spawn the ambulance going straight through direction d */
static void spawn_emergency_vehicle(int d) {
    int slot = -1;
    for (int i = 0; i < MAX_CARS; i++) {
        if (!cars[d][i].active) { slot = i; break; }
    }
    if (slot < 0) {
        /* lane full - reuse the least-advanced car's slot */
        float least = 1e18f;
        slot = 0;
        for (int i = 0; i < MAX_CARS; i++) {
            float prog;
            switch (d) {
                case DIR_NORTH: prog =  cars[d][i].y; break;
                case DIR_SOUTH: prog = -cars[d][i].y; break;
                case DIR_EAST:  prog =  cars[d][i].x; break;
                default:        prog = -cars[d][i].x; break;
            }
            if (prog < least) { least = prog; slot = i; }
        }
    }

    Car *c = &cars[d][slot];
    memset(c, 0, sizeof(*c));
    c->active = 1;
    c->intent = MOVE_STRAIGHT;
    c->is_emergency = 1;
    c->r = 0.97f; c->g = 0.97f; c->b = 0.97f;

    float lane_perp = lane_coord(d, MOVE_STRAIGHT);
    switch (d) {
        case DIR_NORTH: c->x = lane_perp; c->y = -CAR_LEN; break;
        case DIR_SOUTH: c->x = lane_perp; c->y = g_win_h + CAR_LEN; break;
        case DIR_EAST:  c->y = lane_perp; c->x = -CAR_LEN; break;
        case DIR_WEST:  c->y = lane_perp; c->x = g_win_w + CAR_LEN; break;
    }

    g_emg_dir = d;
    g_emg_idx = slot;
    g_emg_status = EV_APPROACHING;
}

/* spawn the ambulance on a new emergency and track its status */
static void update_emergency_vehicle(void) {
    int cur = g_state->emergency_active;

    /* new emergency */
    if (cur && !g_prev_emergency) {
        spawn_emergency_vehicle(g_state->emergency_dir);
    }
    g_prev_emergency = cur;

    if (g_emg_idx >= 0) {
        Car *e = &cars[g_emg_dir][g_emg_idx];
        if (!e->active || !e->is_emergency) {
            /* drove off-screen */
            g_emg_status = EV_COMPLETED;
            g_emg_completed_frame = frame;
            g_emg_idx = -1;
        } else if (e->in_box) {
            g_emg_status = EV_CROSSING;
        } else {
            g_emg_status = EV_APPROACHING;
        }
    } else if (g_emg_status == EV_COMPLETED) {
        /* hold COMPLETED a moment, then clear the panel */
        if (frame - g_emg_completed_frame > 75) {
            g_emg_status = EV_NONE;
        }
    }
}

/* publish live queue lengths to shared memory. a car counts as waiting
 * while it's active and hasn't entered the intersection yet, so the count
 * drops as a direction clears instead of only ever growing. */
static void publish_sim_demand(void) {
    int total[NUM_DIRS] = {0, 0, 0, 0};
    int lt[NUM_DIRS] = {0, 0, 0, 0};
    for (int d = 0; d < NUM_DIRS; d++) {
        for (int i = 0; i < MAX_CARS; i++) {
            Car *c = &cars[d][i];
            if (!c->active || c->in_box) continue;
            total[d]++;
            if (c->intent == MOVE_LEFT) lt[d]++;
        }
    }
    sem_mutex_lock(g_sem_id, SEM_SHM_WRITE);
    for (int d = 0; d < NUM_DIRS; d++) {
        g_state->sim_waiting[d] = total[d];
        g_state->sim_lt_waiting[d] = lt[d];
    }
    sem_mutex_unlock(g_sem_id, SEM_SHM_WRITE);
}

/* ============================================================
 *  Status overlay (top + bottom bars)
 * ============================================================ */

static void draw_overlay(void) {
    /* Top bar */
    rect(CX, g_win_h - 22, g_win_w, 44, 0.05f, 0.05f, 0.10f);
    glColor3f(0.95f, 0.85f, 0.20f);
    text_at(15, g_win_h - 18, "REAL-TIME TRAFFIC LIGHT CONTROL SYSTEM",
            GLUT_BITMAP_HELVETICA_18);

    glColor3f(0.75f, 0.75f, 0.75f);
    text_at(g_win_w - 280, g_win_h - 18,
            "SR = Straight/Right    LT = Left Turn",
            GLUT_BITMAP_HELVETICA_12);

    /* Bottom bar */
    rect(CX, 45, g_win_w, 90, 0.05f, 0.05f, 0.10f);

    char buf[256];
    glColor3f(1.0f, 1.0f, 1.0f);

    int elapsed = (int)(time(NULL) - g_state->phase_start_time);
    snprintf(buf, sizeof(buf), "Phase:  %-14s    Elapsed: %2d s",
             phase_to_string(g_state->active_phase), elapsed);
    text_at(15, 70, buf, GLUT_BITMAP_9_BY_15);

    snprintf(buf, sizeof(buf),
             "Vehicles waiting:    N=%2d   S=%2d   E=%2d   W=%2d",
             g_state->sim_waiting[DIR_NORTH],
             g_state->sim_waiting[DIR_SOUTH],
             g_state->sim_waiting[DIR_EAST],
             g_state->sim_waiting[DIR_WEST]);
    text_at(15, 50, buf, GLUT_BITMAP_9_BY_15);

    snprintf(buf, sizeof(buf),
             "Safety violations: %d    Timing violations: %d",
             g_state->safety_violation_count,
             g_state->timing_violation_count);
    text_at(15, 30, buf, GLUT_BITMAP_9_BY_15);

    snprintf(buf, sizeof(buf),
             "Config:  green>=%ds  yellow=%ds  all-red=%ds  ped=%ds  max-wait=%ds",
             g_state->min_green_sec, g_state->yellow_sec, g_state->all_red_sec,
             g_state->ped_crossing_sec, g_state->max_wait_sec);
    glColor3f(0.7f, 0.7f, 0.7f);
    text_at(15, 12, buf, GLUT_BITMAP_8_BY_13);

    if (g_state->ped_crossing_active) {
        glColor3f(0.30f, 1.0f, 0.30f);
        text_at(g_win_w - 280, 30, "PEDESTRIAN CROSSING ACTIVE",
                GLUT_BITMAP_HELVETICA_18);
    }
}

/* ============================================================
 *  Pedestrians (per reference Section 14)
 *
 *  Each crosswalk has its own zebra strip outside the intersection.
 *  When the corresponding PED_X signal is WALK, pedestrians spawn
 *  at one end of the crosswalk and walk across.  When the signal
 *  flips back to DONT_WALK they finish crossing but no new ones spawn.
 * ============================================================ */

#define MAX_PEDS 24              /* per crosswalk (larger for continuous spawn) */
#define PED_SPEED_MIN 1.6f       /* px/frame at 25fps -> 40 px/s */
#define PED_SPEED_MAX 2.8f       /* up to 70 px/s, individual variation */
#define PED_RADIUS 4.0f

typedef struct {
    int   active;
    float x, y;
    float tx, ty;     /* target */
    float speed;      /* per-pedestrian speed (variation per Section 2.2) */
    int   color_idx;
} Ped;

static Ped peds[NUM_DIRS][MAX_PEDS];
static long last_ped_spawn[NUM_DIRS] = {0, 0, 0, 0};

/* Crosswalk position info.  Each crosswalk is a rectangle outside the
 * intersection box.  Pedestrians walk along one axis. */
typedef struct {
    float x0, y0, x1, y1;   /* bounding rectangle of crosswalk */
    int   walk_along_x;     /* 1 = pedestrians walk in +/-x direction; 0 = along y */
    float signal_box_x, signal_box_y;   /* WALK/DONT_WALK signal location */
} Crosswalk;

static const Crosswalk crosswalks[NUM_DIRS] = {
    /* DIR_NORTH: crosswalk on north edge of intersection */
    {  CX - ROAD_HW, CY + ROAD_HW,
       CX + ROAD_HW, CY + ROAD_HW + 28,
       1,
       CX + ROAD_HW + 50, CY + ROAD_HW + 50 },
    /* DIR_SOUTH */
    {  CX - ROAD_HW, CY - ROAD_HW - 28,
       CX + ROAD_HW, CY - ROAD_HW,
       1,
       CX - ROAD_HW - 50, CY - ROAD_HW - 50 },
    /* DIR_EAST */
    {  CX + ROAD_HW,      CY - ROAD_HW,
       CX + ROAD_HW + 28, CY + ROAD_HW,
       0,
       CX + ROAD_HW + 50, CY - ROAD_HW - 50 },
    /* DIR_WEST */
    {  CX - ROAD_HW - 28, CY - ROAD_HW,
       CX - ROAD_HW,      CY + ROAD_HW,
       0,
       CX - ROAD_HW - 50, CY + ROAD_HW + 50 },
};

static void spawn_ped(int crosswalk_idx) {
    int slot = -1;
    for (int i = 0; i < MAX_PEDS; i++) {
        if (!peds[crosswalk_idx][i].active) { slot = i; break; }
    }
    if (slot < 0) return;

    Ped *p = &peds[crosswalk_idx][slot];
    p->active = 1;
    p->color_idx = rand() % 4;
    /* Speed variation per Section 2.2: random in [PED_SPEED_MIN, PED_SPEED_MAX] */
    p->speed = PED_SPEED_MIN + ((float)rand() / RAND_MAX) * (PED_SPEED_MAX - PED_SPEED_MIN);

    const Crosswalk *cw = &crosswalks[crosswalk_idx];
    /* Random direction: left-to-right or right-to-left */
    int reverse = rand() & 1;
    if (cw->walk_along_x) {
        float mid_y = (cw->y0 + cw->y1) * 0.5f + (rand() % 10 - 5);
        p->y = mid_y; p->ty = mid_y;
        if (!reverse) { p->x = cw->x0 + 5; p->tx = cw->x1 - 5; }
        else          { p->x = cw->x1 - 5; p->tx = cw->x0 + 5; }
    } else {
        float mid_x = (cw->x0 + cw->x1) * 0.5f + (rand() % 10 - 5);
        p->x = mid_x; p->tx = mid_x;
        if (!reverse) { p->y = cw->y0 + 5; p->ty = cw->y1 - 5; }
        else          { p->y = cw->y1 - 5; p->ty = cw->y0 + 5; }
    }
}

static void update_peds(void) {
    for (int d = 0; d < NUM_DIRS; d++) {
        /* Continuous spawning per Section 2.1:
         *   random interval 0.4-1.2 s (10-30 frames @25fps)
         *   batch 1-3 pedestrians
         *   stops the instant ped_signal flips to DONT_WALK
         */
        if (g_state->ped_signal[d] == WALK && !g_state->emergency_active) {
            long interval = 10 + rand() % 21;   /* 10..30 frames */
            if (frame - last_ped_spawn[d] >= interval) {
                int batch = 1 + rand() % 3;
                for (int b = 0; b < batch; b++) spawn_ped(d);
                last_ped_spawn[d] = frame;
            }
        }
        /* Move active pedestrians toward target (existing peds keep walking
         * even after WALK turns off — finishes the crossing safely) */
        for (int i = 0; i < MAX_PEDS; i++) {
            Ped *p = &peds[d][i];
            if (!p->active) continue;
            float dx = p->tx - p->x;
            float dy = p->ty - p->y;
            float dist = sqrtf(dx*dx + dy*dy);
            if (dist <= p->speed) {
                p->active = 0;   /* arrived at target */
            } else {
                p->x += p->speed * dx / dist;
                p->y += p->speed * dy / dist;
            }
        }
    }
}

static void draw_peds(void) {
    static const float colors[][3] = {
        {1.0f, 0.85f, 0.20f},   /* yellow shirt */
        {0.30f, 0.90f, 0.90f},  /* cyan */
        {1.0f, 0.55f, 0.30f},   /* orange */
        {0.85f, 0.30f, 0.85f},  /* purple */
    };
    for (int d = 0; d < NUM_DIRS; d++) {
        for (int i = 0; i < MAX_PEDS; i++) {
            const Ped *p = &peds[d][i];
            if (!p->active) continue;
            const float *col = colors[p->color_idx];
            /* Body: small filled circle for head */
            disc(p->x, p->y + 4, PED_RADIUS, col[0], col[1], col[2]);
            /* Body line */
            glColor3f(col[0]*0.7f, col[1]*0.7f, col[2]*0.7f);
            glLineWidth(2.5f);
            glBegin(GL_LINES);
            glVertex2f(p->x, p->y);
            glVertex2f(p->x, p->y - 5);
            /* Legs */
            glVertex2f(p->x, p->y - 5);
            glVertex2f(p->x - 2, p->y - 9);
            glVertex2f(p->x, p->y - 5);
            glVertex2f(p->x + 2, p->y - 9);
            glEnd();
        }
    }
}

/* Draw a small WALK/DONT_WALK signal box outside each crosswalk */
static void draw_ped_signals(void) {
    static const char *names[NUM_DIRS] = {"PED-N", "PED-S", "PED-E", "PED-W"};
    for (int d = 0; d < NUM_DIRS; d++) {
        float sx = crosswalks[d].signal_box_x;
        float sy = crosswalks[d].signal_box_y;
        /* Box housing */
        rect(sx, sy, 26, 32, 0.05f, 0.05f, 0.05f);
        /* Indicator */
        if (g_state->ped_signal[d] == WALK) {
            /* Green walking figure (simplified) */
            disc(sx, sy + 7, 6, 0.10f, 0.95f, 0.20f);   /* head */
            glColor3f(0.10f, 0.95f, 0.20f);
            glLineWidth(2.5f);
            glBegin(GL_LINES);
            glVertex2f(sx, sy + 1); glVertex2f(sx, sy - 5);     /* body */
            glVertex2f(sx, sy - 5); glVertex2f(sx - 3, sy - 9); /* leg */
            glVertex2f(sx, sy - 5); glVertex2f(sx + 3, sy - 9); /* leg */
            glEnd();
        } else {
            /* Red standing figure */
            disc(sx, sy + 7, 6, 0.95f, 0.10f, 0.10f);
            glColor3f(0.95f, 0.10f, 0.10f);
            glLineWidth(2.5f);
            glBegin(GL_LINES);
            glVertex2f(sx, sy + 1); glVertex2f(sx, sy - 5);
            glVertex2f(sx, sy - 5); glVertex2f(sx - 2, sy - 9);
            glVertex2f(sx, sy - 5); glVertex2f(sx + 2, sy - 9);
            glEnd();
        }
        /* Label */
        glColor3f(0.9f, 0.9f, 0.9f);
        text_at(sx - 14, sy - 22, names[d], GLUT_BITMAP_HELVETICA_10);

        /* Pending request indicator (flashing yellow per Section 14.5) */
        if (g_state->ped_request[d] && g_state->ped_signal[d] == DONT_WALK) {
            if ((frame / 12) % 2 == 0) {
                glColor3f(1.0f, 0.85f, 0.10f);
                rect(sx + 22, sy, 12, 12, 1.0f, 0.85f, 0.10f);
                glColor3f(0.05f, 0.05f, 0.05f);
                text_at(sx + 19, sy - 3, "!", GLUT_BITMAP_HELVETICA_12);
            }
        }
    }
}

/* Detect and overlay safety violations on crosswalks per Section 14.7 */
static void draw_safety_overlay(void) {
    int flash = (frame / 6) % 2;
    for (int d = 0; d < NUM_DIRS; d++) {
        if (g_state->ped_signal[d] != WALK) continue;
        int unsafe = 0;
        for (int s = 0; s < NUM_SIGNALS; s++) {
            LightState ls = g_state->signal_state[s];
            if (ls == RED) continue;
            if (ped_conflicts_with_signal((Direction)d, (SignalID)s)) { unsafe = 1; break; }
        }
        if (unsafe && flash) {
            const Crosswalk *cw = &crosswalks[d];
            glColor4f(1.0f, 0.0f, 0.0f, 0.45f);
            glBegin(GL_QUADS);
            glVertex2f(cw->x0, cw->y0);
            glVertex2f(cw->x1, cw->y0);
            glVertex2f(cw->x1, cw->y1);
            glVertex2f(cw->x0, cw->y1);
            glEnd();
            glColor3f(1.0f, 1.0f, 1.0f);
            text_at(cw->x0, (cw->y0 + cw->y1) * 0.5f, "SAFETY VIOLATION",
                    GLUT_BITMAP_HELVETICA_12);
        }
    }
}

/* ============================================================
 *  Emergency vehicle info panel (source, destination, status)
 * ============================================================ */
static void draw_emergency_panel(void) {
    if (g_emg_status == EV_NONE) return;

    float x0 = g_win_w - 286, x1 = g_win_w - 12;
    float y1 = g_win_h - 54,  y0 = y1 - 150;

    /* Panel background */
    glColor4f(0.10f, 0.02f, 0.02f, 0.92f);
    glBegin(GL_QUADS);
    glVertex2f(x0, y0); glVertex2f(x1, y0);
    glVertex2f(x1, y1); glVertex2f(x0, y1);
    glEnd();

    /* Flashing border */
    int fl = (frame / 6) % 2;
    if (fl) glColor3f(1.0f, 0.15f, 0.15f);
    else    glColor3f(1.0f, 0.65f, 0.10f);
    glLineWidth(2.5f);
    glBegin(GL_LINE_LOOP);
    glVertex2f(x0, y0); glVertex2f(x1, y0);
    glVertex2f(x1, y1); glVertex2f(x0, y1);
    glEnd();
    glLineWidth(1.0f);

    char buf[128];
    float tx = x0 + 14;

    /* Title */
    if (fl) glColor3f(1.0f, 0.30f, 0.30f);
    else    glColor3f(1.0f, 0.85f, 0.25f);
    text_at(tx, y1 - 24, "EMERGENCY VEHICLE", GLUT_BITMAP_HELVETICA_18);

    glColor3f(0.95f, 0.95f, 0.95f);
    snprintf(buf, sizeof(buf), "From:    %s",
             direction_to_string(g_state->emergency_from));
    text_at(tx, y1 - 48, buf, GLUT_BITMAP_9_BY_15);

    snprintf(buf, sizeof(buf), "To:      %s",
             direction_to_string(g_state->emergency_to));
    text_at(tx, y1 - 67, buf, GLUT_BITMAP_9_BY_15);

    snprintf(buf, sizeof(buf), "Heading: %s",
             direction_to_string(g_state->emergency_dir));
    text_at(tx, y1 - 86, buf, GLUT_BITMAP_9_BY_15);

    const char *st = "-";
    if      (g_emg_status == EV_APPROACHING) { st = "APPROACHING";
             glColor3f(1.0f, 0.90f, 0.30f); }
    else if (g_emg_status == EV_CROSSING)    { st = "CROSSING INTERSECTION";
             glColor3f(1.0f, 0.55f, 0.15f); }
    else if (g_emg_status == EV_COMPLETED)   { st = "COMPLETED";
             glColor3f(0.35f, 1.0f, 0.35f); }
    snprintf(buf, sizeof(buf), "Status:  %s", st);
    text_at(tx, y1 - 109, buf, GLUT_BITMAP_9_BY_15);

    glColor3f(0.62f, 0.62f, 0.68f);
    text_at(tx, y1 - 132, "Tracked: flashing white ambulance",
            GLUT_BITMAP_8_BY_13);
}

/* ============================================================
 *  GLUT callbacks
 * ============================================================ */

static void display_cb(void) {
    glClearColor(0.18f, 0.45f, 0.20f, 1.0f);  /* grass green */
    glClear(GL_COLOR_BUFFER_BIT);
    glLoadIdentity();

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    draw_roads();
    draw_all_cars();
    draw_all_signals();
    draw_peds();
    draw_ped_signals();
    draw_safety_overlay();
    draw_overlay();
    draw_emergency_panel();

    glutSwapBuffers();
}

static void reshape_cb(int w, int h) {
    g_win_w = w; g_win_h = h;
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluOrtho2D(0, w, 0, h);
    glMatrixMode(GL_MODELVIEW);
}

static void timer_cb(int v) {
    (void)v;
    frame++;
    update_cars();
    update_emergency_vehicle();
    update_peds();
    maybe_spawn();
    publish_sim_demand();
    glutPostRedisplay();
    glutTimerFunc(40, timer_cb, 0);   /* 25 fps */
}

static void on_term(int sig) {
    (void)sig;
    _exit(0);
}

void graphics_run(IntersectionState *shared) {
    g_state = shared;
    signal(SIGTERM, on_term);
    memset(cars, 0, sizeof(cars));
    memset(peds, 0, sizeof(peds));
    srand((unsigned)getpid());

    int argc = 1;
    char *argv[] = { (char *)"traffic_controller", NULL };

    glutInit(&argc, argv);
    glutInitDisplayMode(GLUT_DOUBLE | GLUT_RGB);
    glutInitWindowSize(WIN_W, WIN_H);
    glutCreateWindow("Real-Time Traffic Light Control System");

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluOrtho2D(0, WIN_W, 0, WIN_H);
    glMatrixMode(GL_MODELVIEW);

    glutDisplayFunc(display_cb);
    glutReshapeFunc(reshape_cb);
    glutTimerFunc(40, timer_cb, 0);

    printf("[Graphics] window opened (%dx%d)\n", WIN_W, WIN_H);
    glutMainLoop();
    _exit(0);
}
