/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A level run by a classic module, as test data (RFC Section 14.3): the four classes and the tables a server
   declares for it, with the registered names of Section 16 in the order Section 16 recommends, the steps 14.3 gives,
   and the exact mark on the movement fields; and a seeded world of such a level, kept in rows shaped as a game keeps
   them (tests/api/game_shapes.h) and handed to the library as an engine would hand it.

   The profile. The entity class "kp.entity", the player class "kp.player", the sound event "kp.sound" and the input
   class "kp.usercmd" (classes 1 to 4), and the eleven tables of Section 16, "kp.models" = 1 and "kp.sounds" = 2 among
   them, in four shapes from one source: the server's declarations (kpnp_class_desc, kpnp_table_desc, kpnp_level_desc
   with the movement "kp.pmove"), the client's bindings (kpnp_class_bind), the codec's declarations (kpnp_classdef,
   kpnp_tabledef and a kpnp_table_env over them) and the reference model's (kpnp_test_refmodel.h). The entries and
   lengths of the tables, and the encodings 14.3 leaves open, are the fixture's own choice.

   The world. Entities 1 to the number of clients are the players (14.3); the others are born and removed as the
   world runs. The game keeps each entity in a record of its own (kc_edict) whose state is not at its start and
   holds "parts" and "lighting" without a length in front; every tick the world copies the state into the staging
   rows (gs_edict, strided by the record) that kpnp_rows points at, because a BYTES binding needs the length in front
   of the bytes. Each tick moves entities, turns them, changes frames, sets the one-tick "event" field on some,
   changes "parts" and "lighting" now and then, and gives each client a player row, a rising list of the entities it
   sees and its area bits. The same seed gives the same world on every compiler: every value lies on the step its
   field is sent at, so the conversion to the wire is exact. Not part of the library. */

#ifndef KPNP_TEST_CLASSIC_H
#define KPNP_TEST_CLASSIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "game_shapes.h"
#include "kpnp/codec/class.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_refmodel.h"

/* The classes, by index; the class number is the index plus one. */
enum { KC_ENTITY = 0, KC_PLAYER = 1, KC_SOUND = 2, KC_USERCMD = 3, KC_CLASSES = 4 };

#define KC_TABLES 11u
#define KC_TABLE_MODELS 1u
#define KC_TABLE_SOUNDS 2u
#define KC_TABLE_IMAGES 4u
#define KC_ENTRY_MAX 2047u    /* the longest a table entry can be (the level's own strings) */
#define KC_MAX_FIELDS 69u     /* the player class has the most fields */
#define KC_MAX_CLIENTS 64u
#define KC_MAX_EDICTS 1024u
#define KC_VIS_BYTES 8u
#define KC_SCENE_SPEED_MAX 800u /* a play world's fastest speed: a position stays within 16 bits of eighths */
#define KC_SCENE_TURN_MAX 180u

/* One field of the profile: its declaration (7.2, 7.3) and where it lives in its row (kpnp_field_bind). */
typedef struct kc_field {
	const char *name;
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
	uint32_t ctype;  /* KPNP_CT_* */
	uint32_t scale;
	size_t offset;
	size_t capacity; /* for a BYTES member */
} kc_field;

/* The profile in every shape the tests use. Large: keep it in static storage. */
typedef struct kc_profile {
	kpnp_field_bind bind[KC_CLASSES][KC_MAX_FIELDS];
	kpnp_field_desc desc[KC_CLASSES][KC_MAX_FIELDS];
	kpnp_class_desc cls[KC_CLASSES];
	kpnp_class_bind cbind[KC_CLASSES];
	kpnp_fielddef fdef[KC_CLASSES][KC_MAX_FIELDS];
	kpnp_classdef def[KC_CLASSES];
	kpnp_table_desc table[KC_TABLES];
	kpnp_tabledef tdef[KC_TABLES];
	kpnp_table_env env;   /* table_of answers from tdef; user is the profile */
	kpnp_level_desc level;
	kref_class ref[KC_CLASSES];
	kref_member member[KC_CLASSES][KC_MAX_FIELDS];
} kc_profile;

/* The fields of class k (KC_ENTITY ...) in declaration order, and their number. */
const kc_field *kc_fields(size_t k, size_t *count);

/* The options of kc_profile_init_opts, each off by default. */
#define KC_OPT_FRESH_OLD_ORIGIN 1u /* old_origin.x, .y and .z of the entity class carry KPNP_FIELD_FRESH (16) */

/* Fills every shape of the profile: kc_profile_init_opts with no option. */
void kc_profile_init(kc_profile *p);
/* Fills every shape of the profile from its one source, with the options opts (KC_OPT_*). */
void kc_profile_init_opts(kc_profile *p, uint32_t opts);

/* As an engine starts a classic level: kpnp_server_level_begin with the profile's level, then the tables, then the
   classes; the first result that is not KPNP_OK, else KPNP_OK. */
kpnp_result kc_server_level(const kc_profile *p, kpnp_server *s);
/* As an engine binds its rows: kpnp_client_bind with the four bindings. */
kpnp_result kc_client_bind(const kc_profile *p, kpnp_client *c);
/* The reference model's level with this serial: the tables, then the classes. */
kref_result kc_ref_level(const kc_profile *p, kref_model *m, uint64_t serial);

/* ---- the world ---- */

/* The scene a world plays. */
typedef enum kc_scene_kind {
	KC_SCENE_STRESS = 0, /* the stress world: most entities move, change frame and are seen, every tick */
	KC_SCENE_PLAY = 1    /* a play world: most entities stand, and each client sees what is near its player */
} kc_scene_kind;

typedef struct kc_scene {
	kc_scene_kind kind;       /* STRESS (zero): the stress world, draw for draw; the rest unused */
	uint32_t movers_pm;       /* per mille of the non-player entities that move */
	uint32_t animated_pm;     /* per mille that advance their frame each tick */
	uint32_t event_pm;        /* per mille chance a present entity fires an "event" at a tick */
	uint32_t churn_pm;        /* per mille of the present entities born or removed in a second */
	uint32_t players_moving_pm;
	uint32_t speed;           /* units a second of a mover or a moving player */
	uint32_t turn_deg;        /* the most a moving player turns in a tick, degrees */
	uint32_t radius;          /* a client sees the entities within this distance of its player; 0: all present (the
	                             world's "visible" must be at least "present", so that no view is cut short) */
	uint32_t entries;         /* table entries set at the level's begin, at most kc_scene_entries_max(), spread over
	                             the tables in proportion to their size; 0: none */
	uint32_t entry_len;       /* their mean length in bytes, 1 to KC_ENTRY_MAX (each entry within its table's) */
	bool crowd;               /* every player and mover starts in one area of radius 512 */
} kc_scene;

typedef struct kc_world_config {
	uint64_t seed;
	uint32_t clients;   /* 1 to KC_MAX_CLIENTS */
	uint32_t present;   /* the entities the world keeps, players included, about; a stress world refuses more than
	                       kc_world_present_max (its random fill and removals would never reach it) */
	uint32_t visible;   /* the entities each client sees */
	uint32_t edicts;    /* entity numbers 0 to edicts - 1; at most KC_MAX_EDICTS */
	kc_scene scene;     /* zero: the stress world */
} kc_world_config;

/* The state of an entity as the game keeps it: "parts" and "lighting" with their lengths apart from the bytes. */
typedef struct kc_estate {
	float origin[3];
	float old_origin[3];
	float angles[3];
	float scale;
	int32_t modelindex;
	int32_t frame;
	int32_t skinnum;
	int32_t solid;
	int32_t sound;
	int32_t event;
	uint32_t effects;
	uint32_t renderfx;
	uint32_t renderfx2;
	uint8_t parts_len;
	uint8_t lighting_len;
	uint8_t parts[GS_BYTES_CAP];
	uint8_t lighting[GS_BYTES_CAP];
} kc_estate;

/* The game's record of an entity: the state is not at its start. */
typedef struct kc_edict {
	int32_t inuse;
	int32_t area;
	kc_estate s;
	uint32_t think;
} kc_edict;

/* What the world did over its ticks, for tests of its shape. */
typedef struct kc_world_counts {
	uint64_t births;
	uint64_t removals;
	uint64_t events;
	uint64_t moves;
	uint64_t bytes_changes;
} kc_world_counts;

typedef struct kc_world {
	kc_world_config cfg;
	kpnp_test_rand rng;
	uint64_t tick;
	kc_world_counts counts;
	kc_edict ent[KC_MAX_EDICTS];
	gs_edict stage[KC_MAX_EDICTS];          /* the rows kpnp_rows points at */
	kpnp_class_id class_of[KC_MAX_EDICTS];  /* class 1 for an entity in use, 0 for none */
	gs_player player[KC_MAX_CLIENTS];
	uint64_t input[KC_MAX_CLIENTS];
	uint8_t mover[KC_MAX_EDICTS];           /* play: moves (a player: moves while it plays) */
	uint8_t animated[KC_MAX_EDICTS];        /* play: advances its frame each tick */
	uint8_t heading[KC_MAX_EDICTS];         /* play: a mover's direction, 0 to 31 (11.25 degrees each) */
	uint16_t yaw[KC_MAX_CLIENTS];           /* play: a player's yaw, in 65536ths of a turn */
	uint32_t churn_acc;                     /* play: the churn owed, in thousandths of an entity */
	kpnp_entity visible[KC_MAX_CLIENTS][KC_MAX_EDICTS];
	size_t visible_count[KC_MAX_CLIENTS];
	uint8_t vis[KC_MAX_CLIENTS][KC_VIS_BYTES];
} kc_world;

/* A world at tick 0 (staged); NULL for a configuration out of range or when memory is short. */
kc_world *kc_world_create(const kc_world_config *cfg);

/* The table entries of the world's scene: entry k (0 to entries - 1) as table, index and value; false past the last
   (for a stress scene, and when cap is below the entry's length: KC_ENTRY_MAX bytes hold any). The same world gives the same
   entries on every compiler, and the same entries at every level. */
bool kc_scene_entry(const kc_world *w, uint32_t k, kpnp_table_id *t, kpnp_table_ix *ix, uint8_t *value, size_t cap,
	size_t *len);
/* The most table entries a scene can set: every table's entries, less index 0 of the models, sounds and images,
   which an engine keeps empty. */
uint32_t kc_scene_entries_max(void);
/* The most a stress world of clients players and edicts entity numbers keeps present: the players and 8/9 of the
   other numbers above 0. Its fill takes free numbers at random and removes one in ten of those it finds in use, so
   it settles near 10/11 of them and would not end above; 8/9 leaves a margin. A play world fills directly and has
   no such bound. 0 for a configuration with no room (edicts below clients + 2). */
uint32_t kc_world_present_max(uint32_t clients, uint32_t edicts);
void kc_world_destroy(kc_world *w);
/* The next tick: the game moves, then the staging rows and the clients' views are rebuilt. */
void kc_world_step(kc_world *w);

/* The tick's rows as kpnp_server_tick takes them, and what client i (0 to clients - 1) sees, as
   kpnp_server_snapshot takes it; the pointers are into the world, valid until its next step. */
void kc_world_rows(const kc_world *w, kpnp_rows *out);
void kc_world_view(const kc_world *w, uint32_t i, kpnp_view *out);
/* The entity number of client i's player (14.3: i + 1). */
uint32_t kc_player_entity(uint32_t i);

/* The wire values of the tick by the reference model: every entity in use (kc_world_wire), and what client i is
   shown when nothing is held back, its player record at entity 0 (kc_client_wire). The map is cleared first and
   its tick set to the world's. */
kref_result kc_world_wire(const kc_world *w, const kc_profile *p, kref_map *out);
kref_result kc_client_wire(const kc_world *w, const kc_profile *p, uint32_t i, kref_map *out);

#endif /* KPNP_TEST_CLASSIC_H */
