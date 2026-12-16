// aidriver -- retail's AI racer brain above PsychoDriver: AIDriver (Speed.elf AI/AIDriver.cpp,
// 0x80067f78..0x80069950) over AICarController (0x8004a224..0x8004dc80) and CarController
// (0x8005b9f8..0x8005bf50), the WinRoadRace goal and its actions (JustDrive, GetUnstuck,
// AccidentRecovery, EndOfRace), DrivingInformation (0x8004dc8c..0x8004e858) and DrivingChoice's
// driving-location path (0x8005ee10..0x80060b70). Each think builds a DriveTarget along the
// car's FuturePoints and a desired speed from the route's driving-line speeds; PsychoDriver then
// turns them into one frame of controls. New for NFSUG-3DS (TASKS.md #62); docs/retail_ai.md is
// the write-up.
//
// The cars each AI sees are retail's Avoidables (Speed.elf Avoidable.cpp 0x80182438..0x80183758):
// every racing car registers one AiAvoidable with the AiWorld (ai_init does it for the AI cars,
// ai_world_add_avoidable for the player), and ai_avoidables_update refreshes their predicted
// DriveTargets once per frame before the AI steps (World::DoTimestep's AvoidableUpdate).
//
// Per frame, for each AI car, before the physics step (retail: World::DoTimestep runs the
// controllers' Think, then each Car's driver Drive, then the movers):
//     ai_step(ai, dt);                             // Think + PsychoDriver::Drive + the controls
//     ai_move_physics(car->car, probe, user, dt);  // or the collision world's equivalent
// and once per frame for the world, before the cars: ai_world_tick(world, dt) (or set its fields
// yourself) and ai_avoidables_update(world).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "carsim.h"
#include "drivetarget.h"
#include "futurepoints.h"
#include "psychodriver.h"
#include "trackpath.h"
#include "trackroute.h"

#define AI_TICKS_PER_SECOND 4000  // WorldTimer ticks (r13 - 0x5508; 0.00025 s each)
#define AI_MAX_RACERS 8           // the think round robin is frame % 8
#define AI_MAX_NEARBY 16          // NearbyAvoidableList: 16 entries of 0x38 bytes (+0x8..+0x388)
#define AI_MAX_HITS 8             // PORT: the Collisions with other cars the caller passes
#define AI_MAX_AVOIDABLES 16      // PORT: the AvoidableList (r13 - 0x5524) is a linked list

// AIActionType (the values ChooseNewAction 0x80068374 switches on).
enum {
	AI_ACTION_PASS = 0,
	AI_ACTION_AVOID_AVOIDABLE = 1,
	AI_ACTION_AVOID_CROSS_TRAFFIC = 2, // AIActionAvoidCrossTraffic (the ambient cross traffic)
	AI_ACTION_AVOID_AS_TRAFFIC = 3,    // AIActionAvoidAvoidableAsTraffic (a traffic car's)
	AI_ACTION_DRAFT = 4,
	AI_ACTION_BLOCK = 5,
	AI_ACTION_JUST_DRIVE = 7,
	AI_ACTION_DRIVE_TRAFFIC_LANE = 8,  // AIActionDriveTrafficLane (a traffic car's default)
	AI_ACTION_PULL_OVER = 9,
	AI_ACTION_I_JUST_GOT_HIT = 12,     // AIActionIJustGotHit
	AI_ACTION_I_JUST_GOT_HIT_DRAG = 13, // AIActionIJustGotHitDragRace
	AI_ACTION_HIT_WALL_DRAG = 16,      // AIActionHitWallDragRace
	AI_ACTION_GET_UNSTUCK = 10,
	AI_ACTION_ACCIDENT_RECOVERY = 14,
	AI_ACTION_END_OF_RACE = 17,
	AI_ACTION_OBEY_INTERSECTIONS = 0x12,  // AIActionObeyTrafficIntersections (a traffic car's)
	AI_ACTION_PICK_ROUTE_TO_AVOID_ANIMATION = 0x13,  // AIActionPickRouteToAvoidAnimation (a drag
	                                                 // racer's, the train on track 1201)
	AI_ACTION_CHOOSE = 0x14  // "let the goal choose" (AICarController +0x3f4's idle value)
};

// DriverInfo +0x4: who drives an Avoidable's car (IsPlayerCar 0x8018281c, IsAIRaceCar 0x80182864,
// IsTrafficCar 0x801828dc). (Car +0x24, the controller type, numbers them 3 AI racer, 4 traffic.)
enum {
	AI_DRIVER_HUMAN = 1,   // a player
	AI_DRIVER_RACER = 2,   // an AI racer
	AI_DRIVER_TRAFFIC = 3  // a traffic car
};

// Car::SetMovementMode 0x80024440 (Car +0x28): what moves the car each frame.
enum {
	AI_MOVE_NULL = 0,     // NullMover: it stays where it is (a traffic car with collisions off)
	AI_MOVE_PHYSICS = 1,  // PhysicsMover: the full car sim
	AI_MOVE_TRAFFIC = 2,  // TrafficMover: kinematic, along its DriveTarget (traffic.c)
	AI_MOVE_MELLOW = 3    // MellowMover (NFSUG-3DS: not ported; the full car sim instead)
};

struct AiCar;

// Avoidable (0x1bc bytes): a car the AI drivers see and steer around.
typedef struct AiAvoidable {
	const CarSim* car;         // +0x1b8: its WorldObject (position +0x5c, velocity +0x6c, rotation)
	const struct AiCar* ai;    // GetCarController: its AICarController, NULL for a human
	int driver;                // AI_DRIVER_*
	float bbMin[3], bbMax[3];  // GetLocalBoundingBox 0x80182680: the GJK primitive's box, car space
	const float* trackDist;    // GetDistanceAroundTrack 0x80182ad8: the car's Car +0x7ec, m
	DriveTarget dt;            // +0x8: Update 0x80182590's prediction of where it will drive
} AiAvoidable;

// An AnimationMover's CAnimCtrl (worldobj.c WoAnimState): IsPlaying, the frame (+0x64), the last
// frame (+0x60) and the speed (+0x5c).
typedef struct {
	bool playing;
	float frame, end, speed;
} AiAnimState;

// What the AI reads off the race and the world (all PORT: retail reads globals).
typedef struct {
	uint32_t tick;           // the WorldTimer, ticks (r13 - 0x5508)
	uint32_t raceStartTick;  // TheRaceStartTick / Race +0x10: 0 or 0x7fffffff while not started
	int shortcutSecs;        // the race's TrackInfo (r13 - 0x7a0c) +0xb8: the seconds of race
	                         // before a racer may take a signpost; -1 (0xffff) the grace period
	int frame;               // eFrameCounter (r13 - 0x6878): the think round robin
	int direction;           // the race direction (DAT_802f56dc): 0 forwards, 1 backwards
	bool canStart;           // Race::CanAICarsStartDriving 0x80037524 (the GO)
	bool racing;             // PsychoDriver's TractionControlAllowed test (Car +0x1c +0x10 == 0)
	bool drag;               // a drag race: DAT_802f5730 (TheRaceParameters +0x60) or r13 - 0x7a54
	int laps;                // TheRaceParameters +0x30 (DAT_802f5700): the race's laps
	float startPercent;      // Race +0x550[+0x54e]: the start line's track percent (0..100)
	float secsToGo;          // Race::GetNumSecondsUntilGoWillBeDisplayed 0x80037ba4 (race.c)
	int numRacers;           // World +0x20 - +0x1c: the AI racers in the round robin
	int numTraffic;          // World +0x18 - +0x24: the traffic cars in theirs
	const uint8_t* difficulty;  // TheDifficultyInfo 0x8030740c (GLOBALB chunk 0x34B00), LE
	                            // floats; NULL: the speed multiplier 1 and no random offsets
	uint32_t seed;           // World::Random's seed (World +0x?, bRandom)
	AiAvoidable* avoidables[AI_MAX_AVOIDABLES];  // the AvoidableList (r13 - 0x5524), in order
	int numAvoidables;
	// DecideBoostFactor 0x8004c534's inputs (the catch-up rubber band), set by the caller.
	bool catchUp;            // TheRaceParameters +0x128 (DAT_802f57f8): the catch-up option
	bool pointToPoint;       // +0x2c (DAT_802f56fc)
	int traffic;             // +0x10 (DAT_802f56e0): the traffic option (2 / 3: the other graphs)
	int numPlayers;          // +0x34 (DAT_802f5704)
	float trackLength;       // TheTrackPathManager +0x00, m
	uint32_t raceTime;       // Race +0x14, ticks
	bool havePlayer;         // player 1's RacingCar (r13 - 0x7ab4, numPlayers == 1)
	float playerProgress;    // its RacingCar +0x14 (laps + the lap fraction)
	int playerRank;          // its RacingCar +0x0a (1 = leader)
	float playerSpeed;       // its Car +0x3d0, m/s
	float playerSpeedRatio;  // Player::GetSpeedRatio 0x80031bd4: Player +0xa8's mean
	float playerWeight;      // TheRaceParameters +0x12c[player] (InitWithDefaults 0x80033128: 1)
	// The world's AnimationMover a type-9 signpost names (+0x14: the drag tracks' train engine,
	// WorldEntity 0x24cebc53), set by the caller each frame (worldobj.c). trainOn false: none.
	bool trainOn;
	uint32_t trainEntity;    // its WorldEntity id
	AiAnimState trainEngine; // the engine's AnimationMover
	AiAnimState trainTail;   // TrainEngine +0x94's (the first TrainCar)
	float trainDelay;        // the engine's AnimationMover +0x58
	float (*trainDatAtFrame)(float frame);  // AnimationMover::GetDATAtFrame 0x80181e30
} AiWorld;

// AIAction (0x1ec..0x1f4 bytes: AIPlan +0..+0x10, the DriveTarget at +0x14).
typedef struct {
	int type;          // +0x1e4
	int score;         // +0x1e0
	bool timeout;      // AIPlan +0x0: lifetime >= 0 (SetTimeout 0x80062400)
	uint32_t start;    // AIPlan +0x4: the tick it was made
	float lifetime;    // AIPlan +0x8, seconds
	int status;        // AIPlan +0xc: 0 running, 1 accomplished, 2 failed, 3 expired
	DriveTarget dt;    // +0x14
	bool pointsValid;  // +0x1c0
	float speed;       // +0x1c4: the desired speed when not using the line's
	float time;        // +0x1c8
	float p3;          // +0x1cc
	bool useLineSpeed; // +0x1d0
	bool speedBool;    // +0x1d4: SetDesiredSpeed's bool
	bool catchUp;      // +0x1d8
	bool nitrous;      // +0x1dc
	uint32_t tick1e8;  // +0x1e8: JustDrive's last IsDriveable try / GetUnstuck's and
	                   // AccidentRecovery's start
	float minLife;     // GetUnstuck +0x1ec
	bool hasMinLife;   // GetUnstuck +0x1f0
	bool resetAsked;   // AccidentRecovery +0x1ec
	const AiAvoidable* av;  // Pass +0x1e8 (the car it passes) / Block +0x1e8 (the Car it blocks) /
	                        // AvoidAvoidableAsTraffic +0x1e8 (the car ahead)
	float passF;       // Pass +0x1ec (ChooseNewAction's local_3c: 0)
	uint32_t passTick; // Pass +0x1f0: when the target was (re)chosen
	float avTime;      // AvoidAvoidableAsTraffic +0x1ec: the time to the car ahead
	float avThresh;    // AvoidAvoidableAsTraffic +0x1f0: the following distance (30)
	// AvoidAvoidable (+0x1e8 is `av`, the car it avoids).
	float aaF;         // +0x1ec: the ctor's float (ChooseNewAction passes the score's bool, 0 / 1)
	bool aaOk;         // +0x1f0: the last MakeNewChoice / IsDriveable found a way
	uint32_t aaTick;   // +0x1f4: when the choice was last made
	uint32_t aaStart;  // +0x1f8
	float aaEnd;       // +0x1fc: the ctor's float + 2: done that many seconds after the start
	bool aaSide;       // +0x200: the choice is on the preferred side
	// AvoidCrossTraffic (+0x1e8 `av`, the car; +0x1ec `avTime`, the time to it).
	const struct CrossTrafficEmitter* ctEmitter;  // +0x1f0: its emitter (a traffic car's +0x4d0)
	float ctWindow;    // +0x1f4: the ctor's float (ChooseNewAction's DAT_8026d080: 2 s)
	uint32_t ctStart;  // +0x1f8
	float ctEnd;       // +0x1fc: the time to it + 2 (DAT_8026d878)
	// ObeyTrafficIntersections.
	struct TrafficIntersection* oiInter;  // +0x1e8: the intersection ahead
	bool oiStopped;    // +0x1ec: came to a stop at it (MustStopBeforeProceeding then lets it go)
	int oiWay;         // +0x1f0: DecideWayToProceed's eIntersectionWayToProceed (unused retail)
	// PickRouteToAvoidAnimation.
	bool prOnRoute;    // +0x1e8: the FuturePoints took the type-9 signpost
} AiAction;

// NearbyAvoidable (0x38 bytes): one car around, relative to the FuturePoints.
typedef struct {
	float latVel;      // +0x00: its velocity less mine, across the road (each rotated by its point)
	float alongVel;    // +0x04: and along it
	float halfL;       // +0x08: its half size across the road (the box blended by its heading)
	float halfD;       // +0x0c: and along it
	float D;           // +0x10: its distance along the FuturePoints
	float L;           // +0x14: its offset from the car-class driving line (GetDrivingLineIndex: 0)
	float laneL[6];    // +0x18: from traffic lanes 11..16
	int closest;       // +0x30: the FuturePoint at D (GetClosestPoint(D, 0, 0))
	const AiAvoidable* av;  // +0x34
} AiNearby;

// DrivingChoice (0x10 bytes).
typedef struct {
	int type;                // +0x0: 0 none, 1 the driving location, 2 / 3 a side of an avoidable
	const AiAvoidable* av;   // +0x4: the avoidable of types 2 and 3
	float offset;            // +0x8: the offset from the line (type 1)
	bool wide;               // +0xc: BuildDriveTargetAroundAvoidable's extra 4 m
} AiChoice;

typedef struct AiCar {
	CarSim* car;
	AiWorld* world;
	PsychoDriver pd;         // AICarController +0x4 (the CarDriver)
	int carClass;            // RideInfo::GetCarClass: the car's driving line
	int skill;               // GetSkillLevel 0x8004d7b8 (DriverInfo's), -1..
	int slot;                // its place in the World's AI racer list (the round robin)
	int carNumber;           // Car +0xa (GracePeriodIsActive's 101..149 test)
	float halfWidth;         // PORT: CalculateMyHalfSizeL 0x80183758 (the model's bounding box)
	TrackPathCoord coord;    // PORT: Car +0x7d8 (its dist is Car +0x7ec), kept by ai_step
	float closestPlayer;     // PORT: World::GetDistanceToClosestPlayer, set by the caller (m)
	bool finished;           // PORT: RacingCar +0x10 != 0 (crossed the line)
	int lapsDone;            // PORT: RacingCar +0x09 (Car +0x1c +9), set by the caller
	bool wallContact;        // PORT: one of the car's Collisions has a wallish track polygon
	bool wallHit;            // PORT: and one of those had an impulse in the last 0.2 s summing
	                         // over 10 (PsychoDriver::Drive's steering boost), set by the caller
	                         // (IsWallInvolved 0x8006dd0c), set by the caller
	// PORT: the car's live Collisions with other cars (CollisionBody +0x1a, GetCollision; the
	// Collision's +0x48 impulse sum), in list order, set by the caller (coll_world_car_hits).
	const AiAvoidable* hitAv[AI_MAX_HITS];
	float hitImpulse[AI_MAX_HITS];
	int numHits;
	float dragLaunch;        // +0x494: a drag race's launch time (0 unset; < 0: s before the GO)

	// DrivingInformation (AICarController +0x2c).
	DrivingLocation loc;     // +0x38c
	AiChoice choice;         // +0x398
	FuturePoints fp;         // +0x3a8
	AiNearby near[AI_MAX_NEARBY];  // +0x8: the NearbyAvoidableList, the farthest ahead first
	int nearCount;           // +0x4
	int myIndex;             // +0x388: this car's entry, -1 none
	AiAvoidable self;        // PORT: this car's Avoidable (retail: one per Car, in the World)

	// AICarController.
	bool haveGoal;           // +0x3fc: the WinRoadRace goal
	bool haveAction;         // +0x3f8
	AiAction action;
	int forced;              // +0x3f4: an action to switch to at the next InterruptAction
	uint32_t sticky[8];      // CarController +0x8: the sticky signpost decisions
	int signpostChosen;      // AIDriver +0x478: a type-2 signpost it will take, -1 none
	// AnimationToAvoidInfo (AIDriver +0x4d4; SetAnimation 0x800690e8, Clear 0x800691ac).
	bool animSet;            // +0x4d4: the entity (non-NULL)
	float animDist;          // +0x4d8: GetDATAtFrame(animFrame1)
	float animFrame1;        // +0x4dc: the signpost's +0x18 (the engine reaches the crossing)
	float animFrame2;        // +0x4e0: its +0x1c (the tail has passed it)
	int crossedTimer;        // +0x47c: ticks after crossing a signpost +8 == 1 (Timer)
	int offsetIndex;         // +0x404: the random point offset for the line speed
	uint32_t offsetTick;     // +0x400
	uint32_t lastUnstuck;    // +0x408: JustCalledGetUnstuckAction
	bool stopped;            // +0x410: StopDriving
	int myClosest;           // +0x498: the FuturePoint ahead of the car (s8), -1 none
	uint32_t lastThink;      // +0x4b4
	AiChoice prevChoice;     // +0x49c: the choice at the last think's start
	const AiAvoidable* exclude;  // +0x3e8: FixupAvoidableToExcludeFromCollisionPrediction's
	const AiAvoidable* ignoredAv;  // AIDriver +0x4b8: ShouldWeAvoidThisAvoidable's "no" (1 s)
	uint32_t ignoredTick;    // AIDriver +0x4bc
	uint32_t nosStarted;     // AIDriver +0x4c8: JustStartedNitrous 0x80069928 (0 from the ctor)
	uint32_t nosStopped;     // +0x4cc: JustStoppedNitrous 0x80069934
	uint32_t nosRising;      // +0x4d0: since when the line speeds ahead keep rising, 0 not
	int personality;         // PORT: GetPersonalityType (DriverInfo +0x72e), 0 unless set
	int lastLoggedAction;    // PORT: for the action-change log line
	float thinkTimer;        // +0x3f0
	float boost;             // +0x4ac: DecideBoostFactor's factor (unclamped; the line speed's)
	float carBoost;          // Car +0x400: the same, at least 1 (the caller's carsim_set_boost)
	bool boostOn;            // +0x46c: 1 from the ctor (a racer); traffic: 0
	uint32_t boostTick;      // +0x420: the last update
	bool boostTarget;        // +0x470: the player it rubber-bands to (player 1 here)
	float progress;          // PORT: its RacingCar +0x14, set by the caller
	int rank;                // PORT: its RacingCar +0x0a, set by the caller
	float boostDist, boostPos, boostSpeed;  // PORT: the factor's parts, for the log
	int stuckTimer;          // +0x42c: ticks to the next stuck sample (6000)
	AiAverage stuckAvg;      // +0x430: Average(10) of the progress rate
	int unstuckTimer;        // AIDriver +0x4c0 (6000)
	AiAverage unstuckAvg;    // AIDriver +0x4c4: Average(5)
	float lastProgressDist;  // PORT: the track distance at the last sample (the rate's)
	float lastUnstuckDist;

	// TrafficController (Speed.elf 0x8018e84c..0x8018fc50) in place of AIDriver: `traffic` set.
	bool traffic;
	int trafficDir;          // +0x4c4: SetDirection's (0 the routes forwards, 1 backwards)
	bool crossed;            // +0x4b8: crossed its cross-traffic emitter's opposite spot
	                         // (HasCrossedOppositePrimaryTeleportationSpot 0x8018f05c)
	CrossTrafficEmitter* emitter;  // +0x4d0: its CrossTrafficEmitter (SetCrossTrafficEmitter)
	bool ambient;            // the goal: AIGoalBeAmbientTrafficCar (5, IsAmbientCar 1) when set,
	                         // else AIGoalBeTrafficCar (4); CreateNewCar / TeleportCar pick it
	bool teleportMe;         // +0x4bc: off its routes: the teleporter takes it
	bool collOff;            // +0x4c0: DisableCollisions was called
	float maxSpeed;          // +0x4cc: 24.5865 (ctor); GetMaxSpeed caps it there
	int prevRoute;           // +0x3ec: SetCurrentRoute's last route number, 0xff none
	uint32_t teleportTick;   // +0x4d4: MarkLastTeleportationTime
	int movement;            // Car +0x28: AI_MOVE_* (the caller runs the mover)
	bool active;             // Car +0x4b0: cleared with the collisions, set again with them
	// PORT: what CheckForMajorCollisions 0x8018faac reads off the car's CollisionBody (+0x1a
	// count, each Collision's +0x48 impulse sum), set by the caller before ai_traffic_step.
	int collCount;
	float collMaxImpulse;
	// PORT: the racer's Collisions as AIActionGetUnstuck reads them (GetCollision over the body's
	// +0x1a count): each one's age (s) and GetCollisionClassification 0x8004fdac (0 / 1 the sides,
	// 2 / 3 the ends), set by the caller before ai_step.
#define AI_MAX_COLL 8
	bool zoneCheck;          // PORT: Think reached FindResetZone this frame (the caller runs it)
	int nColl;
	float collAge[AI_MAX_COLL];
	int collClass[AI_MAX_COLL];

	// Car's headlights and horn (Car::HonkAndOrBlinkHeadlights 0x80027d10, UpdateHeadlightsAndHorn
	// 0x80027d90): a traffic car flashes and honks at the player it slows for.
	bool hbLights;           // Car +0x81c: flash the headlights while on
	bool hbHorn;             // Car +0x820: sound the horn while on
	bool hbTwice;            // Car +0x824: 0 a second burst after a gap of d1
	uint32_t hbTick;         // Car +0x828: when it started
	float hbD1, hbD3, hbD2;  // Car +0x82c / +0x830 / +0x834: the on time, the second burst's, the gap
	bool brightLights;       // Car +0x83c: the headlights' +1 (CarRenderInfo::RenderFlare)
	bool hornOn;             // the driver's honk (vtable +0x9c / +0xa4 / +0xac)
	int hbCount;             // PORT: bursts started (the test log)
} AiCar;

// AIDriver::AIDriver(Car*) 0x80067f78 (+ AICarController / CarController ctors). `slot` is the
// car's index among the AI racers (0..7), `halfWidth` its half width in metres (<= 0: from the
// wheel track; PORT).
void ai_init(AiCar* a, AiWorld* w, CarSim* car, int carClass, int skill, int slot, float halfWidth);
// AICarController::JustReset 0x8004ad20: after the caller reset the car onto the road.
void ai_just_reset(AiCar* a);
// One frame: AIDriver::Think 0x800682bc (the controller's think on its round-robin frame), then
// PsychoDriver::Drive 0x80063b50, then the controls into the CarSim (pd_apply).
void ai_step(AiCar* a, float dt);

// HowLongForThisCarToCoverThisDistance 0x8005a28c: the seconds to cover `d` m at the car's speed
// (Car +0x3d0) and forward acceleration (Car::GetForwardAcceleration 0x80028f40); 99999 when
// neither moves it.
float ai_how_long_to_cover(const CarSim* car, float d);
// Car::UpdateHeadlightsAndHorn 0x80027d90 (Car::FinishMovement, every frame, any car but a
// human's): brightLights and hornOn from the last HonkAndOrBlinkHeadlights.
void ai_update_headlights_and_horn(AiCar* a);
// The start-line state (PsychoDriver::EnableStartLineState 0x800698bc / Disable 0x800698c8):
// on during the countdown (revs in neutral, brakes on), off at the GO (low gear, launch).
void ai_set_start_line(AiCar* a, bool on);
// The action to switch to at the next think (AICarController +0x3f4 read by InterruptAction
// 0x8004c3a4), e.g. AI_ACTION_END_OF_RACE.
void ai_force_action(AiCar* a, int type);
// NFSUG-3DS: the car crossed the finish line: stops the stuck sampling (RacingCar +0x10) and
// forces EndOfRace (retail keeps JustDrive; see docs/retail_ai.md).
void ai_finish(AiCar* a);

// The world clock: tick += dt x 4000, frame++ (PORT: retail's WorldTimer / eFrameCounter).
void ai_world_tick(AiWorld* w, float dt);
// Avoidable::Avoidable 0x80182484 for a human's car (e.g. the player's); ai_init makes each AI
// car's own. bbMin / bbMax: its car-space bounding box (NULL: from the wheels, PORT); trackDist:
// where its track distance lives. ai_world_add_avoidable puts it at the end of the AvoidableList.
void ai_avoidable_init(AiAvoidable* av, const CarSim* car, const struct AiCar* ai, int driver,
	const float bbMin[3], const float bbMax[3], const float* trackDist);
bool ai_world_add_avoidable(AiWorld* w, AiAvoidable* av);
// AvoidableUpdate 0x80182438: each avoidable's predicted DriveTarget (an AI car's own target, a
// human's straight line ahead). Once per frame, before the cars' ai_step.
void ai_avoidables_update(AiWorld* w);
// NFSUG-3DS: the car's car-space bounding box (its CarCollisionBody's), which sets its Avoidable's
// box and CalculateMyHalfSizeL 0x80183758 (the half width).
void ai_set_bounding_box(AiCar* a, const float bbMin[3], const float bbMax[3]);
// PORT: a short name of an AIActionType for logs.
const char* ai_action_name(int type);
// PORT: Car::Move for a car whose driver is PsychoDriver -- the physics step without
// RealDriver::Drive (carsim_update less drive()). The collision world needs the same split
// (a carsim_move_without_drive), see docs/retail_ai.md.
void ai_move_physics(CarSim* c, CarSimProbe probe, void* user, float dt);

// ---- traffic cars: TrafficController (Speed.elf 0x8018e84c..0x8018fc50) with the BeTrafficCar
// and BeAmbientTrafficCar (cross traffic) goals and their actions (DriveTrafficLane,
// AvoidAvoidableAsTraffic). traffic.c runs them; see docs/retail_traffic.md.
//
// TrafficController::TrafficController 0x8018e84c: `slot` is the car's place among the traffic
// cars (the think round robin), `carNumber` its Car +0x8 (the first think's stagger). Registers its
// Avoidable (AI_DRIVER_TRAFFIC) with the world; the movement starts as AI_MOVE_TRAFFIC.
void ai_traffic_init(AiCar* a, AiWorld* w, CarSim* car, int carClass, int slot, int carNumber, float halfWidth);
// SetDirection 0x8018eaec: 0 drives the routes forwards, 1 backwards (DrivingInformation's
// FuturePoints are rebuilt in that direction).
void ai_traffic_set_direction(AiCar* a, int dir);
// SetCurrentRoute 0x8018f720 (vtable +0x2c): lane -1 picks the nearest traffic lane at `pt`.
void ai_traffic_set_current_route(AiCar* a, TrackRoute* r, TrackRoutePoint* pt, int lane);
// Race::SetInitialRoutesForAI 0x80037834 for one AI racer: `route` its grid slot's route
// (TrackInfo +0xa8, -1 none); `first` the first AI racer. Returns the route number set, -1 none.
int ai_set_initial_route(AiCar* a, int route, bool first);
// JustReset 0x8018f22c (vtable +0x6c): after the caller reset the car onto `pt` (Car::
// ResetToRoutePoint): collisions back on, a fresh DriveTrafficLane and its first target.
void ai_traffic_just_reset(AiCar* a);
// One frame: Think 0x8018ec48 (on the car's round-robin frame), PsychoDriver::Drive, the controls
// into the CarSim. The caller then moves the car by a->movement.
void ai_traffic_step(AiCar* a, float dt);
void ai_traffic_disable_collisions(AiCar* a);  // DisableCollisions 0x8018eb50
// EnableCollisions 0x8018ebac; `inWorld`: the CollisionBody's vtable +0xac (NFSUG-3DS: in the
// collision world), else the car stays unmoved.
void ai_traffic_enable_collisions(AiCar* a, bool inWorld);
// SetToPhysicsMode 0x8018fba0 (the collision response's call on a TrafficMover car).
void ai_traffic_set_to_physics_mode(AiCar* a);
void ai_traffic_mark_last_teleportation_time(AiCar* a);  // 0x8018faa0
// SetCrossTrafficEmitter 0x8018eb1c: the old emitter's car count (+0x100) down, the new one's up.
void ai_traffic_set_cross_traffic_emitter(AiCar* a, CrossTrafficEmitter* e);
// PORT: the car's present traffic lane, -1 none (for tests / logs).
int ai_traffic_lane(const AiCar* a);

// Read-outs for HUDs / tests.
int ai_route_point(const AiCar* a);        // the current route point's index, -1 none
float ai_lateral_error(const AiCar* a);    // the car's offset from its DriveTarget, m
