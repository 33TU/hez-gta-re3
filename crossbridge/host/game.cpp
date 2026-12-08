#include "common.h"
#include "crossplatform.h"
#include "platform.h"
#include "Game.h"
#include "Font.h"
#include "Text.h"
#include "Frontend.h"
#include "DMAudio.h"
#include "Timer.h"
#include "ControllerConfig.h"
#include "PlayerPed.h"
#include "PlayerInfo.h"
#include "Script.h"
#include "Pools.h"
#include "Vehicle.h"
#include "Pad.h"
#include "Camera.h"
#include "Automobile.h"
#include "templates.h"
#include "CutsceneMgr.h"
#include "main.h"
#include <AS3/AS3.h>
#include <stdio.h>

void installMenuDevice();
void installGameDevice();

void configureGameAudio(const uint8 *, uint32);
int mixGameAudio();
void serviceGameAudio();

static int
resizeGame(int width, int height)
{
	RsGlobal.maximumWidth = width;
	RsGlobal.maximumHeight = height;
	RwRect rect = {0, 0, width, height};
	RsEventHandler(rsCAMERASIZE, &rect);
	return 0;
}

static int
boot(const uint8 *bank, uint32 bytes, int width, int height)
{
	configureGameAudio(bank, bytes);
	printf("Opening game files\n");
	if(!RsInitialize() || !CGame::InitialiseOnceBeforeRW() || !RsRwInitialize(nil))
		return 0;
	RsGlobal.width = RsGlobal.maximumWidth = width;
	RsGlobal.height = RsGlobal.maximumHeight = height;
	installMenuDevice();
	installGameDevice();
	rw::Texture::setLoadTextures(false);
	printf("Opening RenderWare world\n");
	if(!CGame::InitialiseRenderWare())
		return 0;
	resizeGame(width, height);
	ControlsManager.MakeControllerActionsBlank();
	ControlsManager.InitDefaultControlConfiguration();
	ControlsManager.InitDefaultControlConfigMouse(MousePointerStateHelper.GetMouseSetUp());
	printf("Loading settings and handling\n");
	if(!CGame::InitialiseOnceAfterRW())
		return 0;
	FrontEndMenuManager.m_bMenuActive = false;
	FrontEndMenuManager.m_bGameNotLoaded = false;
	FrontEndMenuManager.m_bStartUpFrontEndRequested = false;
	if(!CGame::Initialise("DATA\\GTA3.DAT"))
		return 0;
	gGameState = GS_PLAYING_GAME;
	printf("Retail script ready: %u mission scripts\n", CTheScripts::NumberOfMissionScripts);
	return 1;
}

// These bits are exchanged with Console.as.
enum MouseButtonFlags
{
	MOUSE_LEFT = 1,
	MOUSE_RIGHT = 2,
	MOUSE_MIDDLE = 4,
	MOUSE_WHEEL_UP = 8,
	MOUSE_WHEEL_DOWN = 16
};

enum FrameFlags
{
	FRAME_RUNNING = 1,
	FRAME_IN_CUTSCENE = 2,
	FRAME_IN_VEHICLE = 4,
	FRAME_HAS_CONTROL = 8,
	FRAME_VEHICLE_NEARBY = 16
};

// Camera motion is read each rendered frame. Buttons and wheel edges are
// consumed by re3's logical frame, which can run at a different rate.
static int mouseDX, mouseDY;

void
readGameMouse(float &x, float &y)
{
	x = mouseDX;
	y = mouseDY;
	mouseDX = mouseDY = 0;
}

void
readGameMouseButtons(CMouseControllerState &state)
{
	int buttons;
	inline_as3("import com.adobe.flascc.CModule; %0 = Object(CModule.vfs.console).sampleMouseButtons();"
	           : "=r"(buttons));
	state.LMB = (buttons & MOUSE_LEFT) != 0;
	state.RMB = (buttons & MOUSE_RIGHT) != 0;
	state.MMB = (buttons & MOUSE_MIDDLE) != 0;
	state.WHEELUP = (buttons & MOUSE_WHEEL_UP) != 0;
	state.WHEELDN = (buttons & MOUSE_WHEEL_DOWN) != 0;
}

static void
restartGame()
{
	FrontEndMenuManager.UnloadTextures();
	CPad::ResetCheats();
	CPad::StopPadsShaking();
	DMAudio.ChangeMusicMode(MUSICMODE_DISABLE);
	CTimer::Stop();

	if(FrontEndMenuManager.m_bWantToLoad) {
		CGame::ShutDownForRestart();
		CGame::InitialiseWhenRestarting();
		FrontEndMenuManager.m_bWantToLoad = false;
		FrontEndMenuManager.m_bWantToRestart = false;
	} else {
		CGame::ShutDown();
		CTimer::Stop();
		// Camera initialization uses this flag to distinguish a load from a fresh start.
		FrontEndMenuManager.m_bWantToRestart = false;
		if(!CGame::Initialise("DATA\\GTA3.DAT")) {
			fprintf(stderr, "Could not start a new game\n");
			exit(1);
		}
	}
	FrontEndMenuManager.m_bGameNotLoaded = false;
	FrontEndMenuManager.m_bFirstTime = false;
}

static int
tick(int diagnostic, int dx, int dy)
{
	mouseDX = dx;
	mouseDY = dy;
	RsEventHandler(rsIDLE, (void *)1);
	if(FrontEndMenuManager.m_bWantToRestart)
		restartGame();
	serviceGameAudio();
	static int frames;
	CPlayerPed *player = FindPlayerPed();
	bool inCar = player && player->InVehicle();
	bool cutscene = CCutsceneMgr::IsRunning();
	bool control = player && !CPad::GetPad(0)->ArePlayerControlsDisabled();
	CVehicle *nearby = nil;
	float closest = 1e8f;
	if(diagnostic && player && !inCar) {
		CVehiclePool *cars = CPools::GetVehiclePool();
		for(int i = 0; i < cars->GetSize(); i++) {
			CVehicle *v = cars->GetSlot(i);
			if(v && v->GetStatus() != STATUS_WRECKED) {
				float d = (player->GetPosition() - v->GetPosition()).MagnitudeSqr();
				if(d < closest) {
					closest = d;
					nearby = v;
				}
			}
		}
	}
	if(++frames == 1 || frames % 50 == 0) {
		printf("Game frame %d time %u cutscene %d", frames, (uint32)CTimer::GetTimeInMilliseconds(),
		       (int)cutscene);
		if(player) {
			CEntity *subject = inCar ? (CEntity *)player->m_pMyVehicle : (CEntity *)player;
			printf(" player %.1f %.1f %.1f vehicle %d", subject->GetPosition().x, subject->GetPosition().y,
			       subject->GetPosition().z, inCar ? subject->GetModelIndex() : -1);
		}
		const CVector &front = TheCamera.GetForward();
		CPad *pad = CPad::GetPad(0);
		printf(" controls %d camera %.3f %.3f %.3f actions %d %d %d", int(control), front.x, front.y, front.z,
		       !!pad->GetWeapon(), !!pad->GetTarget(),
		       inCar ? !!pad->GetLookBehindForCar() : !!pad->GetLookBehindForPed());
		if(nearby)
			printf(" nearest car %d at %.1f %.1f %.1f", nearby->GetModelIndex(), nearby->GetPosition().x,
			       nearby->GetPosition().y, nearby->GetPosition().z);
		for(CRunningScript *s = CTheScripts::pActiveScripts; s; s = s->GetNext())
			if(s->m_bIsMissionScript || s->m_bMissionFlag)
				printf(" mission %.8s", s->m_abScriptName);
		printf("\n");
	}
	return (RsGlobal.quit ? 0 : FRAME_RUNNING) | (cutscene ? FRAME_IN_CUTSCENE : 0) |
	       (inCar ? FRAME_IN_VEHICLE : 0) | (control ? FRAME_HAS_CONTROL : 0) |
	       (closest < 36.0f ? FRAME_VEHICLE_NEARBY : 0);
}

static bool showFPS = true;

void
DrawGameFPS()
{
	static wchar label[24];
	static uint32 lastSample = RsTimer();
	static uint32 frames;
	uint32 now = RsTimer();
	uint32 elapsed = now - lastSample;
	frames++;
	if(elapsed >= 500) {
		char text[24];
		snprintf(text, sizeof(text), "%.0f FPS", frames * 1000.0 / elapsed);
		AsciiToUnicode(text, label);
		lastSample = now;
		frames = 0;
	}
	if(!showFPS || !label[0])
		return;

	CFontDetails previous = CFont::Details;
	CFont::SetFontStyle(FONT_BANK);
	CFont::SetScale(SCREEN_SCALE_X(0.35f), SCREEN_SCALE_Y(0.65f));
	CFont::SetAlphaFade(255.0f);
	CFont::SetSlant(0.0f);
	CFont::SetBackgroundOff();
	CFont::SetPropOn();
	CFont::SetRightJustifyOn();
	CFont::SetRightJustifyWrap(0.0f);
	CFont::SetColor(CRGBA(255, 255, 255, 255));
	CFont::SetDropColor(CRGBA(0, 0, 0, 255));
	CFont::SetDropShadowPosition(1);
	CFont::PrintString(SCREEN_SCALE_FROM_RIGHT(6.0f), SCREEN_SCALE_Y(2.0f), label);
	CFont::Details = previous;
}

static int
key(int code, int down)
{
	RsKeyCodes k;
	switch(code) {
	case 113: // F2
		if(down)
			showFPS = !showFPS;
		return 0;
	case 8: k = rsBACKSP; break;
	case 9: k = rsTAB; break;
	case 13: k = rsENTER; break;
	case 27: k = rsESC; break;
	case 37: k = rsLEFT; break;
	case 38: k = rsUP; break;
	case 39: k = rsRIGHT; break;
	case 40: k = rsDOWN; break;
	case 16: k = rsLSHIFT; break;
	case 17: k = rsLCTRL; break;
	case 20: k = rsCAPSLK; break;
	case 107: k = rsPLUS; break;
	default:
		if(code < 32 || code > 90)
			return 0;
		k = (RsKeyCodes)code;
		break;
	}
	RsKeyStatus event = {(RwInt32)k};
	RsKeyboardEventHandler(down ? rsKEYDOWN : rsKEYUP, &event);
	return 0;
}

int
main()
{
	inline_as3("import com.adobe.flascc.CModule; Object(CModule.vfs.console).startGame(%0,%1,%2,%3,%4);"
	           :
	           : "r"(boot), "r"(tick), "r"(key), "r"(mixGameAudio), "r"(resizeGame));
	AS3_GoAsync();
}
