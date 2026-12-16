#ifndef __GAME_MENU_H__
#define __GAME_MENU_H__

#include <stdbool.h>
#include <stdint.h>
#include "../ui/ui.h"

#define GAME_MENU_MAX_BUTTONS 8
#define GAME_MENU_MAX_CONTROLS 16
#define GAME_MENU_MAX_ACTIONS 16
#define GAME_MENU_MAX_SCREENS 8
#define GAME_MENU_MAX_SUBMENU_DEPTH 8
#define GAME_MENU_TEXT_CAPACITY 128
#define GAME_MENU_ACTION_NAME_CAPACITY 32

typedef enum
{
	GAME_MENU_HIDDEN,
	GAME_MENU_MAIN,
	GAME_MENU_PAUSE,
	GAME_MENU_SUBMENU,
} GameMenuScreen_t;

typedef void (*GameMenuAction_t)(void *userData);

typedef struct
{
	const char *name;
	GameMenuAction_t callback;
	void *userData;
} GameMenuActionBinding_t;

typedef struct
{
	GameMenuAction_t onPause;
	GameMenuAction_t onResume;
	GameMenuAction_t onQuit;
	void *userData;
	const GameMenuActionBinding_t *actions;
	uint32_t actionCount;
} GameMenuCallbacks_t;

typedef struct
{
	char name[GAME_MENU_ACTION_NAME_CAPACITY];
	GameMenuAction_t callback;
	void *userData;
} GameMenuRegisteredAction_t;

typedef struct
{
	char name[GAME_MENU_ACTION_NAME_CAPACITY];
	uint32_t windowID;
	uint32_t index;
	uint32_t settingCount;
	struct
	{
		char label[GAME_MENU_TEXT_CAPACITY];
		uint32_t controlID;
		UI_ControlType type;
	} settings[GAME_MENU_MAX_CONTROLS];
} GameMenuRuntimeScreen_t;

typedef struct
{
	UI_t *ui;
	GameMenuCallbacks_t callbacks;
	uint32_t actionCount;
	GameMenuRegisteredAction_t actions[GAME_MENU_MAX_ACTIONS];
	uint32_t screenCount;
	uint32_t mainScreenIndex;
	uint32_t pauseScreenIndex;
	uint32_t currentScreenIndex;
	uint32_t navigationStackCount;
	uint32_t navigationStack[GAME_MENU_MAX_SUBMENU_DEPTH];
	GameMenuRuntimeScreen_t screens[GAME_MENU_MAX_SCREENS];
	GameMenuScreen_t screen;
} GameMenu_t;

// Only one GameMenu may be active at a time. Keep initialized menus at a stable
// address; their controls are owned by UI_t, which must outlive the menu.
bool GameMenu_Init(GameMenu_t *menu, UI_t *ui, const char *title, GameMenuCallbacks_t callbacks);
bool GameMenu_LoadDescription(GameMenu_t *menu, UI_t *ui, const char *filename, GameMenuCallbacks_t callbacks);
void GameMenu_Destroy(GameMenu_t *menu);

bool GameMenu_ShowMain(GameMenu_t *menu);
bool GameMenu_ShowPause(GameMenu_t *menu);
bool GameMenu_ShowSubMenu(GameMenu_t *menu, const char *name);
bool GameMenu_Hide(GameMenu_t *menu);
// Call on an Escape key-down event to toggle gameplay pause or leave a submenu.
bool GameMenu_HandleEscape(GameMenu_t *menu);
GameMenuScreen_t GameMenu_GetScreen(const GameMenu_t *menu);
bool GameMenu_GetCheckBoxValue(GameMenu_t *menu, const char *screenName, const char *label, bool *value);
bool GameMenu_SetCheckBoxValue(GameMenu_t *menu, const char *screenName, const char *label, bool value);
bool GameMenu_GetSliderValue(GameMenu_t *menu, const char *screenName, const char *label, float *value);
bool GameMenu_SetSliderValue(GameMenu_t *menu, const char *screenName, const char *label, float value);

#endif
