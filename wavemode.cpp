/***
* wavemode.cpp  --  endless HECU survival wave mode (HL SDK 2.3)
*
* WHAT IT DOES
*   Turn it on with the console variable  wave_mode 1  (before loading a map).
*   The player gets a starting loadout and a short countdown, then waves of
*   HECU soldiers hunt them. Endless: it only ends when the player dies.
*
*   - Wave n has 4 + 2n soldiers (up to 36), spawned in groups of 3 near
*     each other (so they form squads), out of sight and at least 800 units
*     away. At most 10 + n/2 are alive at once (up to 20). Soldiers get 5%
*     more health per wave (up to double). Waves 3 and up add shotgunners,
*     and waves 5 and up add grenadier-launchers. Earlier waves leave the
*     weapons to the role patch (or vanilla MP5 grunts).
*   - Every wave soldier always hunts the player.
*   - Score: 100 + 20 x wave per kill, plus 250 x wave for clearing a wave.
*   - Between waves (a 14 second break): +35 health, +20 armor and ammo.
*     The .357 unlocks after wave 3 and the crossbow after wave 5.
*   - Every 3rd cleared wave a security guard joins you, up to 3 at a time,
*     and follows you. Dead guards are replaced the same way.
*   - On the HUD: a countdown, the wave announcement, a status line with
*     wave, score and enemies left, and a final game over screen.
*
*   HECU patches (personalities, roles, desperate fanatics, gun effects)
*   apply to the wave soldiers automatically. Allied guards use the barney
*   patch behavior.
*
* SPAWN POINTS
*   If the map has info_target entities named  wave_spawn,  soldiers spawn
*   there (at least 600 units from the player and out of sight). Otherwise
*   random ground nodes from the node graph are used, so the map needs a
*   node graph.
*
* INTEGRATION
*
*  1) dlls/game.h and dlls/game.cpp -- add the cvar:
*
*        game.h:    extern cvar_t wave_mode;
*        game.cpp:  cvar_t wave_mode = { "wave_mode", "0", FCVAR_SERVER };
*                   and in GameDLLInit():  CVAR_REGISTER( &wave_mode );
*
*  2) dlls/monsters.h -- add these prototypes near the bottom:
*
*        void WavePrecache( void );
*        void WaveCreate( void );
*
*  3) dlls/world.cpp -- in CWorld::Precache():   WavePrecache();
*     dlls/client.cpp -- end of ServerActivate():  WaveCreate();
*
*  4) Add this file to the dlls project / Makefile.
*
* Names match the 2.3 SDK as far as I know. Compile-check against your copy.
***/

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "monsters.h"
#include "weapons.h"
#include "player.h"
#include "talkmonster.h"
#include "nodes.h"

// grunt weapon bits (they are local to hgrunt.cpp)
#ifndef HGRUNT_9MMAR
#define HGRUNT_9MMAR           ( 1 << 0 )
#define HGRUNT_HANDGRENADE     ( 1 << 1 )
#define HGRUNT_GRENADELAUNCHER ( 1 << 2 )
#define HGRUNT_SHOTGUN         ( 1 << 3 )
#endif

extern cvar_t wave_mode;

// ---------------------------------------------------------------------------
// Tuning
// ---------------------------------------------------------------------------
#define WAVE_FIRST_DELAY       10.0f   // seconds before wave 1
#define WAVE_INTERMISSION      14.0f   // seconds between waves
#define WAVE_SPAWN_INTERVAL     1.5f   // seconds between spawn groups
#define WAVE_GROUP_SIZE         3      // soldiers spawned together
#define WAVE_ENEMY_MIN_DIST   800.0f   // spawn at least this far from the player
#define WAVE_ENEMY_MAX_DIST  2500.0f
#define WAVE_MAX_ALLIES         3
#define WAVE_ALLY_EVERY         3      // an ally joins every Nth cleared wave
#define WAVE_MAX_TRACKED       40      // 36 per wave plus margin

enum
{
	WAVE_STATE_WAIT_PLAYER = 0,
	WAVE_STATE_COUNTDOWN,
	WAVE_STATE_ACTIVE,
	WAVE_STATE_OVER
};

// ---------------------------------------------------------------------------
// HUD text
// ---------------------------------------------------------------------------
static void WaveHud( const char *pszText, float x, float y, int channel, float flHold,
                     int r, int g, int b )
{
	hudtextparms_t tp;
	memset( &tp, 0, sizeof( tp ) );

	tp.channel     = channel;
	tp.x           = x;
	tp.y           = y;
	tp.effect      = 0;
	tp.r1 = r;  tp.g1 = g;  tp.b1 = b;  tp.a1 = 255;
	tp.r2 = r;  tp.g2 = g;  tp.b2 = b;  tp.a2 = 255;
	tp.fadeinTime  = 0.1f;
	tp.fadeoutTime = 0.3f;
	tp.holdTime    = flHold;
	tp.fxTime      = 0;

	UTIL_HudMessageAll( tp, pszText );
}

// ---------------------------------------------------------------------------
// Finding places to spawn
// ---------------------------------------------------------------------------
// fMapSpots: use info_target "wave_spawn" points if the map has any.
// fHidden:   the spot must be out of the player's sight.
static BOOL WaveFindSpot( CBaseEntity *pPlayer, float flMin, float flMax,
                          BOOL fHidden, BOOL fMapSpots, Vector &vecOut )
{
	// 1) points placed by the mapper
	if ( fMapSpots )
	{
		Vector candidates[16];
		int n = 0;

		CBaseEntity *pEnt = NULL;
		while ( ( pEnt = UTIL_FindEntityByTargetname( pEnt, "wave_spawn" ) ) != NULL && n < 16 )
		{
			float flDist = ( pEnt->pev->origin - pPlayer->pev->origin ).Length();
			if ( flDist < 600 )
				continue;
			if ( fHidden && pPlayer->FVisible( pEnt->pev->origin ) )
				continue;
			candidates[n++] = pEnt->pev->origin;
		}

		if ( n > 0 )
		{
			vecOut = candidates[ RANDOM_LONG( 0, n - 1 ) ];
			return TRUE;
		}
	}

	// 2) random ground nodes
	if ( !WorldGraph.m_fGraphPresent || !WorldGraph.m_fGraphPointersSet ||
		 WorldGraph.m_cNodes < 1 )
		return FALSE;

	for ( int attempt = 0; attempt < 60; attempt++ )
	{
		CNode &node = WorldGraph.Node( RANDOM_LONG( 0, WorldGraph.m_cNodes - 1 ) );

		if ( !( node.m_afNodeInfo & bits_NODE_LAND ) )
			continue;

		float flDist = ( node.m_vecOrigin - pPlayer->pev->origin ).Length();
		if ( flDist < flMin || flDist > flMax )
			continue;

		Vector vecSpot = node.m_vecOrigin + Vector( 0, 0, 8 );

		TraceResult tr;
		UTIL_TraceHull( vecSpot, vecSpot, dont_ignore_monsters, human_hull, NULL, &tr );
		if ( tr.fStartSolid || tr.fAllSolid )
			continue;

		if ( fHidden && pPlayer->FVisible( vecSpot + Vector( 0, 0, 28 ) ) )
			continue;

		vecOut = vecSpot;
		return TRUE;
	}
	return FALSE;
}

// Create a monster the way the monstermaker does. Returns NULL on failure.
static CBaseMonster *WaveCreateMonster( const char *pszClass, const Vector &vecPos, int iWeapons )
{
	edict_t *pent = CREATE_NAMED_ENTITY( ALLOC_STRING( pszClass ) );
	if ( FNullEnt( pent ) )
		return NULL;

	entvars_t *pevCreate = VARS( pent );
	pevCreate->origin      = vecPos;
	pevCreate->angles      = Vector( 0, RANDOM_FLOAT( 0, 360 ), 0 );
	pevCreate->spawnflags |= SF_MONSTER_FALL_TO_GROUND;
	pevCreate->weapons     = iWeapons;          // 0 = the monster's default
	DispatchSpawn( ENT( pevCreate ) );

	CBaseEntity *pEnt = CBaseEntity::Instance( pent );
	return pEnt ? pEnt->MyMonsterPointer() : NULL;
}

// ---------------------------------------------------------------------------
// The mode entity
// ---------------------------------------------------------------------------
class CWaveMode : public CBaseEntity
{
public:
	void Spawn( void );
	void EXPORT WaveThink( void );

	virtual int Save( CSave &save );
	virtual int Restore( CRestore &restore );
	static TYPEDESCRIPTION m_SaveData[];

	int     m_iState;
	int     m_iWave;
	int     m_iToSpawn;          // still to spawn this wave
	int     m_iScore;
	int     m_iKills;
	int     m_iClears;           // waves cleared so far
	int     m_iSpawnFails;       // consecutive failures to find a spawn spot
	int     m_iLastCount;        // last countdown number shown
	float   m_flStateEnd;
	float   m_flNextSpawn;
	float   m_flNextHud;
	float   m_flNextAlert;

	EHANDLE m_hTracked[WAVE_MAX_TRACKED];
	BOOL    m_fUsed[WAVE_MAX_TRACKED];
	float   m_flSpawnTime[WAVE_MAX_TRACKED];

	EHANDLE m_hAlly[WAVE_MAX_ALLIES];
	float   m_flAllySpawnTime[WAVE_MAX_ALLIES];

private:
	int  CountAlive( void );
	void TrackKills( void );
	void AlertTracked( CBaseEntity *pPlayer );
	void SpawnGroup( CBaseEntity *pPlayer );
	void StartWave( void );
	void WaveCleared( CBaseEntity *pPlayer );
	void GiveStartLoadout( CBaseEntity *pPlayer );
	void GiveRewards( CBaseEntity *pPlayer );
	void SpawnAlly( CBaseEntity *pPlayer );
	void UpdateAllies( CBaseEntity *pPlayer );
};

LINK_ENTITY_TO_CLASS( env_wave_mode, CWaveMode );

TYPEDESCRIPTION CWaveMode::m_SaveData[] =
{
	DEFINE_FIELD( CWaveMode, m_iState,       FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iWave,        FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iToSpawn,     FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iScore,       FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iKills,       FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iClears,      FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iSpawnFails,  FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_iLastCount,   FIELD_INTEGER ),
	DEFINE_FIELD( CWaveMode, m_flStateEnd,   FIELD_TIME ),
	DEFINE_FIELD( CWaveMode, m_flNextSpawn,  FIELD_TIME ),
	DEFINE_FIELD( CWaveMode, m_flNextHud,    FIELD_TIME ),
	DEFINE_FIELD( CWaveMode, m_flNextAlert,  FIELD_TIME ),
	DEFINE_ARRAY( CWaveMode, m_hTracked,       FIELD_EHANDLE, WAVE_MAX_TRACKED ),
	DEFINE_ARRAY( CWaveMode, m_fUsed,          FIELD_BOOLEAN, WAVE_MAX_TRACKED ),
	DEFINE_ARRAY( CWaveMode, m_flSpawnTime,    FIELD_TIME,    WAVE_MAX_TRACKED ),
	DEFINE_ARRAY( CWaveMode, m_hAlly,          FIELD_EHANDLE, WAVE_MAX_ALLIES ),
	DEFINE_ARRAY( CWaveMode, m_flAllySpawnTime, FIELD_TIME,   WAVE_MAX_ALLIES ),
};

IMPLEMENT_SAVERESTORE( CWaveMode, CBaseEntity );

void CWaveMode::Spawn( void )
{
	pev->solid    = SOLID_NOT;
	pev->movetype = MOVETYPE_NONE;
	pev->effects |= EF_NODRAW;

	m_iState = WAVE_STATE_WAIT_PLAYER;

	SetThink( &CWaveMode::WaveThink );
	pev->nextthink = gpGlobals->time + 1.0f;
}

int CWaveMode::CountAlive( void )
{
	int n = 0;
	for ( int i = 0; i < WAVE_MAX_TRACKED; i++ )
	{
		if ( !m_fUsed[i] )
			continue;
		CBaseEntity *pEnt = m_hTracked[i];
		if ( pEnt && pEnt->IsAlive() )
			n++;
	}
	return n;
}

// Score kills. A slot whose soldier died, was gibbed, or vanished is a kill.
void CWaveMode::TrackKills( void )
{
	for ( int i = 0; i < WAVE_MAX_TRACKED; i++ )
	{
		if ( !m_fUsed[i] )
			continue;

		CBaseEntity *pEnt = m_hTracked[i];
		if ( pEnt && pEnt->IsAlive() )
			continue;

		m_fUsed[i]    = FALSE;
		m_hTracked[i] = NULL;
		m_iKills++;
		m_iScore += 100 + 20 * m_iWave;
	}
}

// Every wave soldier always knows where the player is.
void CWaveMode::AlertTracked( CBaseEntity *pPlayer )
{
	for ( int i = 0; i < WAVE_MAX_TRACKED; i++ )
	{
		if ( !m_fUsed[i] )
			continue;

		CBaseEntity *pEnt = m_hTracked[i];
		CBaseMonster *pMon = pEnt ? pEnt->MyMonsterPointer() : NULL;
		if ( !pMon || !pMon->IsAlive() )
			continue;

		// give a new soldier a moment to finish initializing
		if ( gpGlobals->time - m_flSpawnTime[i] < 0.6f )
			continue;

		if ( pMon->m_hEnemy == NULL )
		{
			pMon->m_hEnemy      = pPlayer;
			pMon->m_vecEnemyLKP = pPlayer->pev->origin;
			pMon->SetConditions( bits_COND_NEW_ENEMY );
			pMon->m_IdealMonsterState = MONSTERSTATE_COMBAT;
		}
	}
}

void CWaveMode::SpawnGroup( CBaseEntity *pPlayer )
{
	int iMaxAlive = 10 + m_iWave / 2;
	if ( iMaxAlive > 20 )
		iMaxAlive = 20;

	int iRoom = iMaxAlive - CountAlive();
	if ( iRoom <= 0 )
		return;

	int n = WAVE_GROUP_SIZE;
	if ( n > m_iToSpawn ) n = m_iToSpawn;
	if ( n > iRoom )      n = iRoom;
	if ( n <= 0 )
		return;

	Vector vecSpot;
	if ( !WaveFindSpot( pPlayer, WAVE_ENEMY_MIN_DIST, WAVE_ENEMY_MAX_DIST, TRUE, TRUE, vecSpot ) )
	{
		if ( ++m_iSpawnFails == 10 )
		{
			WaveHud( "NO SPAWN POINTS\nAdd info_target entities named wave_spawn\nor build a node graph for this map",
			         -1, 0.30f, 3, 8.0f, 255, 200, 80 );
		}
		return;
	}
	m_iSpawnFails = 0;

	float flHealthScale = 1.0f + 0.05f * m_iWave;
	if ( flHealthScale > 2.0f )
		flHealthScale = 2.0f;

	for ( int k = 0; k < n; k++ )
	{
		// find a free tracking slot
		int iSlot = -1;
		for ( int i = 0; i < WAVE_MAX_TRACKED; i++ )
		{
			if ( !m_fUsed[i] )
			{
				iSlot = i;
				break;
			}
		}
		if ( iSlot < 0 )
			return;

		// spread the group out a little so they form a squad
		Vector vecPos = vecSpot + Vector( RANDOM_FLOAT( -90, 90 ), RANDOM_FLOAT( -90, 90 ), 0 );
		TraceResult tr;
		UTIL_TraceHull( vecPos, vecPos, dont_ignore_monsters, human_hull, NULL, &tr );
		if ( tr.fStartSolid || tr.fAllSolid )
			vecPos = vecSpot;                    // fall back to the exact spot

		// weapons: 0 leaves it to the role patch or vanilla (MP5 and grenades)
		int iWeapons = 0;
		int iRoll = RANDOM_LONG( 0, 99 );
		if ( m_iWave >= 5 && iRoll < 15 )
			iWeapons = HGRUNT_9MMAR | HGRUNT_GRENADELAUNCHER;
		else if ( m_iWave >= 3 && iRoll < 40 )
			iWeapons = HGRUNT_SHOTGUN;

		CBaseMonster *pMon = WaveCreateMonster( "monster_human_grunt", vecPos, iWeapons );
		if ( !pMon )
			continue;

		// tougher every wave. max_health is read by the desperate patch.
		pMon->pev->health    *= flHealthScale;
		pMon->pev->max_health = pMon->pev->health;

		m_hTracked[iSlot]    = pMon;
		m_fUsed[iSlot]       = TRUE;
		m_flSpawnTime[iSlot] = gpGlobals->time;
		m_iToSpawn--;
	}
}

void CWaveMode::StartWave( void )
{
	m_iWave++;
	m_iToSpawn = 4 + 2 * m_iWave;
	if ( m_iToSpawn > 36 )
		m_iToSpawn = 36;

	m_flNextSpawn = gpGlobals->time;
	m_flNextHud   = gpGlobals->time;
	m_flNextAlert = gpGlobals->time + 2.0f;
	m_iState      = WAVE_STATE_ACTIVE;

	char sz[64];
	sprintf( sz, "WAVE %d", m_iWave );
	WaveHud( sz, -1, 0.30f, 3, 2.5f, 255, 120, 60 );
}

void CWaveMode::GiveStartLoadout( CBaseEntity *pPlayer )
{
	CBasePlayer *pl = (CBasePlayer *)pPlayer;

	pl->GiveNamedItem( "weapon_crowbar" );
	pl->GiveNamedItem( "weapon_9mmhandgun" );
	pl->GiveNamedItem( "weapon_9mmAR" );
	pl->GiveNamedItem( "weapon_shotgun" );

	pl->GiveAmmo( 68,  (char *)"9mm",      _9MM_MAX_CARRY );
	pl->GiveAmmo( 24,  (char *)"buckshot", BUCKSHOT_MAX_CARRY );
	pl->GiveAmmo( 2,   (char *)"ARgrenades", M203_GRENADE_MAX_CARRY );
}

// Health, armor and ammo between waves, plus weapon unlocks.
void CWaveMode::GiveRewards( CBaseEntity *pPlayer )
{
	CBasePlayer *pl = (CBasePlayer *)pPlayer;

	pl->TakeHealth( 35, DMG_GENERIC );

	float flArmor = pl->pev->armorvalue + 20;
	pl->pev->armorvalue = ( flArmor > 100 ) ? 100 : flArmor;

	pl->GiveAmmo( 40, (char *)"9mm",      _9MM_MAX_CARRY );
	pl->GiveAmmo( 12, (char *)"buckshot", BUCKSHOT_MAX_CARRY );
	pl->GiveAmmo( 1,  (char *)"ARgrenades", M203_GRENADE_MAX_CARRY );

	if ( m_iWave >= 3 )
	{
		pl->GiveNamedItem( "weapon_357" );
		pl->GiveAmmo( 6, (char *)"357", _357_MAX_CARRY );
	}
	if ( m_iWave >= 5 )
	{
		pl->GiveNamedItem( "weapon_crossbow" );
		pl->GiveAmmo( 4, (char *)"bolts", BOLT_MAX_CARRY );
	}
}

// A security guard appears near the player and follows them.
void CWaveMode::SpawnAlly( CBaseEntity *pPlayer )
{
	for ( int i = 0; i < WAVE_MAX_ALLIES; i++ )
	{
		CBaseEntity *pEnt = m_hAlly[i];
		if ( pEnt && pEnt->IsAlive() )
			continue;                            // slot taken

		Vector vecSpot;
		if ( !WaveFindSpot( pPlayer, 250, 600, FALSE, FALSE, vecSpot ) )
			return;

		CBaseMonster *pMon = WaveCreateMonster( "monster_barney", vecSpot, 0 );
		if ( !pMon )
			return;

		m_hAlly[i]          = pMon;
		m_flAllySpawnTime[i] = gpGlobals->time;

		WaveHud( "A SECURITY GUARD JOINS YOU", -1, 0.62f, 4, 3.0f, 120, 200, 255 );
		return;
	}
}

// Make allies follow the player (a new guard needs a moment to initialize).
void CWaveMode::UpdateAllies( CBaseEntity *pPlayer )
{
	for ( int i = 0; i < WAVE_MAX_ALLIES; i++ )
	{
		CBaseEntity *pEnt = m_hAlly[i];
		if ( !pEnt || !pEnt->IsAlive() )
		{
			m_hAlly[i] = NULL;
			continue;
		}

		if ( gpGlobals->time - m_flAllySpawnTime[i] < 1.0f )
			continue;

		CTalkMonster *pAlly = (CTalkMonster *)pEnt->MyMonsterPointer();
		if ( pAlly && pAlly->m_hTargetEnt == NULL )
			pAlly->StartFollowing( pPlayer );
	}
}

void CWaveMode::WaveCleared( CBaseEntity *pPlayer )
{
	int iBonus = 250 * m_iWave;
	m_iClears++;
	m_iScore += iBonus;

	GiveRewards( pPlayer );

	if ( m_iClears % WAVE_ALLY_EVERY == 0 )
		SpawnAlly( pPlayer );

	char sz[96];
	sprintf( sz, "WAVE %d CLEARED\n+%d   Score %d", m_iWave, iBonus, m_iScore );
	WaveHud( sz, -1, 0.30f, 3, 4.0f, 120, 255, 120 );

	m_iState      = WAVE_STATE_COUNTDOWN;
	m_flStateEnd  = gpGlobals->time + WAVE_INTERMISSION;
	m_iLastCount  = -1;
}

void CWaveMode::WaveThink( void )
{
	pev->nextthink = gpGlobals->time + 0.25f;

	CBaseEntity *pPlayer = UTIL_FindEntityByClassname( NULL, "player" );
	if ( !pPlayer || m_iState == WAVE_STATE_OVER )
		return;

	// the player died: game over
	if ( m_iState != WAVE_STATE_WAIT_PLAYER && !pPlayer->IsAlive() )
	{
		m_iState = WAVE_STATE_OVER;

		char sz[128];
		sprintf( sz, "GAME OVER\nWave %d   Score %d   Kills %d", m_iWave, m_iScore, m_iKills );
		WaveHud( sz, -1, 0.35f, 3, 10.0f, 255, 80, 60 );
		return;
	}

	switch ( m_iState )
	{
	case WAVE_STATE_WAIT_PLAYER:
		if ( pPlayer->IsAlive() )
		{
			GiveStartLoadout( pPlayer );
			m_iState     = WAVE_STATE_COUNTDOWN;
			m_flStateEnd = gpGlobals->time + WAVE_FIRST_DELAY;
			m_iLastCount = -1;
			WaveHud( "SURVIVE", -1, 0.30f, 3, 3.0f, 255, 120, 60 );
		}
		break;

	case WAVE_STATE_COUNTDOWN:
		{
			UpdateAllies( pPlayer );

			int iLeft = (int)ceil( m_flStateEnd - gpGlobals->time );
			if ( iLeft != m_iLastCount && iLeft > 0 )
			{
				m_iLastCount = iLeft;
				char sz[64];
				sprintf( sz, "WAVE %d IN %d", m_iWave + 1, iLeft );
				WaveHud( sz, -1, 0.50f, 2, 1.2f, 255, 255, 255 );
			}
			if ( gpGlobals->time >= m_flStateEnd )
				StartWave();
		}
		break;

	case WAVE_STATE_ACTIVE:
		{
			TrackKills();
			UpdateAllies( pPlayer );

			if ( gpGlobals->time >= m_flNextAlert )
			{
				m_flNextAlert = gpGlobals->time + 2.0f;
				AlertTracked( pPlayer );
			}

			if ( m_iToSpawn > 0 && gpGlobals->time >= m_flNextSpawn )
			{
				m_flNextSpawn = gpGlobals->time + WAVE_SPAWN_INTERVAL;
				SpawnGroup( pPlayer );
			}

			int nAlive = CountAlive();

			if ( gpGlobals->time >= m_flNextHud )
			{
				m_flNextHud = gpGlobals->time + 1.0f;
				char sz[96];
				sprintf( sz, "Wave %d    Score %d    Enemies %d", m_iWave, m_iScore, m_iToSpawn + nAlive );
				WaveHud( sz, -1, 0.04f, 1, 1.3f, 255, 200, 120 );
			}

			if ( m_iToSpawn == 0 && nAlive == 0 )
				WaveCleared( pPlayer );
		}
		break;
	}
}

// ---------------------------------------------------------------------------
// Hooks called from world.cpp and client.cpp
// ---------------------------------------------------------------------------
void WavePrecache( void )
{
	UTIL_PrecacheOther( "monster_human_grunt" );
	UTIL_PrecacheOther( "monster_barney" );

	// reward weapons
	UTIL_PrecacheOther( "weapon_357" );
	UTIL_PrecacheOther( "weapon_crossbow" );
}

void WaveCreate( void )
{
	if ( !CVAR_GET_FLOAT( "wave_mode" ) )
		return;
	if ( UTIL_FindEntityByClassname( NULL, "env_wave_mode" ) )
		return;

	CBaseEntity::Create( (char *)"env_wave_mode", g_vecZero, g_vecZero, NULL );
}
