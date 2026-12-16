#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../math/math.h"
#include "../font/font.h"
#include "../system/system.h"
#include "../ui/ui.h"
#include "../utils/parser.h"
#include "../utils/tokenizer.h"
#include "menu.h"

#define GAME_MENU_Z_ORDER 1000

// Layout, in UI pixels
#define GAME_MENU_WIDTH 340.0f
#define GAME_MENU_PADDING 20.0f
#define GAME_MENU_HEADER_HEIGHT 74.0f
#define GAME_MENU_DESCRIPTION_HEIGHT 24.0f
#define GAME_MENU_BUTTON_HEIGHT 44.0f
#define GAME_MENU_BUTTON_SPACING 52.0f
#define GAME_MENU_TITLE_SIZE 32.0f
#define GAME_MENU_TEXT_SIZE 16.0f
#define GAME_MENU_LABEL_SIZE 22.0f

static GameMenu_t *activeMenu;

typedef enum
{
	GAME_MENU_CONTROL_BUTTON,
	GAME_MENU_CONTROL_CHECKBOX,
	GAME_MENU_CONTROL_SLIDER,
} GameMenuControlType_t;

typedef struct
{
	GameMenuControlType_t type;
	char label[GAME_MENU_TEXT_CAPACITY];
	union
	{
		char actionName[GAME_MENU_ACTION_NAME_CAPACITY];
		bool checkBoxValue;
		struct
		{
			float min;
			float max;
			float value;
		} slider;
	};
} GameMenuControlDescription_t;

typedef struct
{
	bool defined;
	bool hasTitle;
	bool hasDescription;
	char name[GAME_MENU_ACTION_NAME_CAPACITY];
	char title[GAME_MENU_TEXT_CAPACITY];
	char description[GAME_MENU_TEXT_CAPACITY];
	uint32_t buttonCount;
	uint32_t controlCount;
	GameMenuControlDescription_t controls[GAME_MENU_MAX_CONTROLS];
} GameMenuScreenDescription_t;

typedef struct
{
	uint32_t screenCount;
	GameMenuScreenDescription_t screens[GAME_MENU_MAX_SCREENS];
} GameMenuDescription_t;

static const char *menuKeywords[]=
{
	"menu",
	"screen",
	"title",
	"text",
	"button",
	"checkbox",
	"slider",
};

static void GameMenu_Quit(void *userData);
static void GameMenu_Resume(void *userData);
static void GameMenu_Back(void *userData);
static void GameMenu_InvokeAction(void *userData);
static void GameMenu_OpenSubmenu(void *userData);

static int32_t GameMenu_FindScreen(const GameMenuDescription_t *description, const char *name)
{
	for(uint32_t i=0;i<description->screenCount;i++)
	{
		if(strcmp(name, description->screens[i].name)==0)
			return (int32_t)i;
	}

	return -1;
}

static bool GameMenu_ParseScreen(Parser_t *parser, GameMenuDescription_t *description)
{
	char name[GAME_MENU_ACTION_NAME_CAPACITY];
	if(!Parser_Expect(parser, TOKEN_DELIMITER, '(')||
	   !Parser_Quoted(parser, name, sizeof(name))||
	   !Parser_Expect(parser, TOKEN_DELIMITER, ')'))
		return false;

	if(description->screenCount>=GAME_MENU_MAX_SCREENS)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu description exceeds the limit of %u screens.\n", GAME_MENU_MAX_SCREENS);
		return false;
	}

	if(GameMenu_FindScreen(description, name)>=0)
	{
		DBGPRINTF(DEBUG_ERROR, "Duplicate menu screen '%s'.\n", name);
		return false;
	}

	if(strcmp(name, "quit")==0||strcmp(name, "resume")==0||strcmp(name, "back")==0)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu screen name '%s' is reserved for a built-in action.\n", name);
		return false;
	}

	GameMenuScreenDescription_t *screen=&description->screens[description->screenCount++];
	screen->defined=true;
	strncpy(screen->name, name, sizeof(screen->name)-1);
	if(!Parser_Expect(parser, TOKEN_DELIMITER, '{'))
		return false;

	while(!Parser_Match(parser, TOKEN_DELIMITER, '}'))
	{
		if(Parser_MatchKeyword(parser, "title"))
		{
			if(screen->hasTitle)
			{
				DBGPRINTF(DEBUG_ERROR, "Duplicate title for menu screen '%s'.\n", name);
				return false;
			}

			if(!Parser_Expect(parser, TOKEN_DELIMITER, '(')||
			   !Parser_Quoted(parser, screen->title, sizeof(screen->title))||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ')'))
				return false;

			screen->hasTitle=true;
		}
		else if(Parser_MatchKeyword(parser, "text"))
		{
			if(screen->hasDescription)
			{
				DBGPRINTF(DEBUG_ERROR, "Only one text description is allowed per menu screen.\n");
				return false;
			}

			if(!Parser_Expect(parser, TOKEN_DELIMITER, '(')||
			   !Parser_Quoted(parser, screen->description, sizeof(screen->description))||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ')'))
				return false;

			screen->hasDescription=true;
		}
		else if(Parser_MatchKeyword(parser, "button"))
		{
			if(screen->buttonCount>=GAME_MENU_MAX_BUTTONS)
			{
				DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' exceeds the limit of %u buttons.\n", name, GAME_MENU_MAX_BUTTONS);
				return false;
			}

			if(screen->controlCount>=GAME_MENU_MAX_CONTROLS)
			{
				DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' exceeds the limit of %u controls.\n", name, GAME_MENU_MAX_CONTROLS);
				return false;
			}

			GameMenuControlDescription_t *button=&screen->controls[screen->controlCount];
			if(!Parser_Expect(parser, TOKEN_DELIMITER, '(')||
			   !Parser_Quoted(parser, button->label, sizeof(button->label))||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ',')||
			   !Parser_String(parser, button->actionName, sizeof(button->actionName))||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ')'))
				return false;

			button->type=GAME_MENU_CONTROL_BUTTON;
			screen->buttonCount++;
			screen->controlCount++;
		}
		else if(Parser_MatchKeyword(parser, "checkbox"))
		{
			if(screen->controlCount>=GAME_MENU_MAX_CONTROLS)
			{
				DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' exceeds the limit of %u controls.\n", name, GAME_MENU_MAX_CONTROLS);
				return false;
			}

			GameMenuControlDescription_t *checkBox=&screen->controls[screen->controlCount];
			if(!Parser_Expect(parser, TOKEN_DELIMITER, '(')||
			   !Parser_Quoted(parser, checkBox->label, sizeof(checkBox->label))||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ',')||
			   !Parser_Boolean(parser, &checkBox->checkBoxValue)||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ')'))
				return false;

			if(checkBox->label[0]=='\0')
			{
				DBGPRINTF(DEBUG_ERROR, "Menu checkboxes require a non-empty label.\n");
				return false;
			}

			checkBox->type=GAME_MENU_CONTROL_CHECKBOX;
			screen->controlCount++;
		}
		else if(Parser_MatchKeyword(parser, "slider"))
		{
			if(screen->controlCount>=GAME_MENU_MAX_CONTROLS)
			{
				DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' exceeds the limit of %u controls.\n", name, GAME_MENU_MAX_CONTROLS);
				return false;
			}

			GameMenuControlDescription_t *slider=&screen->controls[screen->controlCount];
			double minValue, maxValue, initialValue;
			if(!Parser_Expect(parser, TOKEN_DELIMITER, '(')||
			   !Parser_Quoted(parser, slider->label, sizeof(slider->label))||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ',')||
			   !Parser_Float(parser, &minValue)||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ',')||
			   !Parser_Float(parser, &maxValue)||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ',')||
			   !Parser_Float(parser, &initialValue)||
			   !Parser_Expect(parser, TOKEN_DELIMITER, ')'))
				return false;

			slider->slider.min=(float)minValue;
			slider->slider.max=(float)maxValue;
			slider->slider.value=(float)initialValue;
			if(slider->label[0]=='\0'||!isfinite(slider->slider.min)||!isfinite(slider->slider.max)||
			   !isfinite(slider->slider.value)||slider->slider.min>=slider->slider.max||
			   slider->slider.value<slider->slider.min||slider->slider.value>slider->slider.max)
			{
				DBGPRINTF(DEBUG_ERROR, "Menu slider '%s' must have a label, an increasing range, and an in-range initial value.\n", slider->label);
				return false;
			}

			slider->type=GAME_MENU_CONTROL_SLIDER;
			screen->controlCount++;
		}
		else
			return Parser_Unexpected(parser, "Unexpected menu declaration,");
	}

	if(!screen->hasTitle)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' is missing a title.\n", name);
		return false;
	}

	return true;
}

static bool GameMenu_ValidateDescription(const GameMenuDescription_t *description)
{
	if(description->screenCount<2||GameMenu_FindScreen(description, "main")<0||GameMenu_FindScreen(description, "pause")<0)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu description must define main and pause screens.\n");
		return false;
	}

	for(uint32_t i=0;i<description->screenCount;i++)
	{
		const GameMenuScreenDescription_t *screen=&description->screens[i];
		if(!screen->defined||!screen->hasTitle||screen->buttonCount==0)
		{
			DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' must have a title and at least one button.\n", screen->name);
			return false;
		}
	}

	return true;
}

static bool GameMenu_ParseDescription(char *buffer, size_t length, GameMenuDescription_t *description)
{
	Tokenizer_t tokenizer;
	Tokenizer_Init(&tokenizer, length, buffer, sizeof(menuKeywords)/sizeof(menuKeywords[0]), menuKeywords);

	Parser_t parser;
	Parser_Init(&parser, &tokenizer);

	if(!Parser_ExpectKeyword(&parser, "menu")||!Parser_Expect(&parser, TOKEN_DELIMITER, '{'))
		return false;

	while(!Parser_Match(&parser, TOKEN_DELIMITER, '}'))
	{
		if(!Parser_ExpectKeyword(&parser, "screen")||!GameMenu_ParseScreen(&parser, description))
			return false;
	}

	if(!Parser_IsEnd(&parser))
		return Parser_Unexpected(&parser, "Unexpected trailing menu content,");

	return GameMenu_ValidateDescription(description);
}

static bool GameMenu_ReadDescription(const char *filename, GameMenuDescription_t *description)
{
	FILE *stream=fopen(filename, "rb");
	if(stream==NULL)
	{
		DBGPRINTF(DEBUG_ERROR, "Unable to open menu description '%s'.\n", filename);
		return false;
	}

	if(fseek(stream, 0, SEEK_END)!=0)
	{
		fclose(stream);
		DBGPRINTF(DEBUG_ERROR, "Unable to seek menu description '%s'.\n", filename);
		return false;
	}

	const long fileLength=ftell(stream);
	if(fileLength<=0||fseek(stream, 0, SEEK_SET)!=0)
	{
		fclose(stream);
		DBGPRINTF(DEBUG_ERROR, "Menu description '%s' is empty or unreadable.\n", filename);
		return false;
	}

	const size_t length=(size_t)fileLength;
	char *buffer=Zone_Malloc(zone, length+1);
	if(buffer==NULL)
	{
		fclose(stream);
		DBGPRINTF(DEBUG_ERROR, "Unable to allocate memory for menu description '%s'.\n", filename);
		return false;
	}

	const size_t bytesRead=fread(buffer, 1, length, stream);
	const bool readFailed=bytesRead!=length;
	fclose(stream);

	if(readFailed)
	{
		Zone_Free(zone, buffer);
		DBGPRINTF(DEBUG_ERROR, "Unable to read menu description '%s'.\n", filename);
		return false;
	}

	buffer[length]='\0';
	const bool parsed=GameMenu_ParseDescription(buffer, length, description);
	Zone_Free(zone, buffer);

	if(!parsed)
		DBGPRINTF(DEBUG_ERROR, "Failed to parse menu description '%s'.\n", filename);

	return parsed;
}

static void GameMenu_SetControlZ(UI_t *ui, uint32_t controlID, int32_t zOrder)
{
	UI_Control_t *control=UI_FindControlByID(ui, controlID);
	if(control==NULL)
		return;

	control->zOrder=zOrder;

	uint32_t titleTextID=UINT32_MAX;
	switch(control->type)
	{
		case UI_CONTROL_WINDOW:
			titleTextID=control->window.titleTextID;
			break;
		case UI_CONTROL_BUTTON:
			titleTextID=control->button.titleTextID;
			break;
		case UI_CONTROL_BARGRAPH:
			titleTextID=control->barGraph.titleTextID;
			break;
		case UI_CONTROL_CHECKBOX:
			titleTextID=control->checkBox.titleTextID;
			break;
		default:
			break;
	}

	UI_Control_t *titleText=UI_FindControlByID(ui, titleTextID);
	if(titleText)
		titleText->zOrder=zOrder;
}

// Shrink the preferred text size if the string would be wider than maxWidth
static float GameMenu_FitTextSize(const char *text, float preferred, float maxWidth)
{
	const float baseWidth=Font_StringBaseWidth(text);
	return baseWidth*preferred>maxWidth?maxWidth/baseWidth:preferred;
}

// Position that centers a string on a point. Glyphs sit slightly high in their cell, hence the Y nudge.
static vec2 GameMenu_CenterText(const char *text, float size, float centerX, float centerY)
{
	return Vec2(centerX-Font_StringBaseWidth(text)*size*0.5f, centerY-size*0.05f);
}

static bool GameMenu_AddLabel(UI_t *ui, uint32_t windowID, const char *text, float preferredSize, float maxWidth, float centerX, float centerY, vec3 color)
{
	const float size=GameMenu_FitTextSize(text, preferredSize, maxWidth);
	const uint32_t textID=UI_AddText(ui, GameMenu_CenterText(text, size, centerX, centerY), size, color, UI_CONTROL_VISIBLE, text);
	if(textID==UINT32_MAX||!UI_WindowAddControl(ui, windowID, textID))
		return false;

	GameMenu_SetControlZ(ui, textID, GAME_MENU_Z_ORDER+1);
	return true;
}

static bool GameMenu_SetScreen(GameMenu_t *menu, GameMenuScreen_t screen, uint32_t screenIndex)
{
	if(menu==NULL||menu->ui==NULL||activeMenu!=menu)
		return false;

	if(screen!=GAME_MENU_HIDDEN&&screenIndex>=menu->screenCount)
		return false;

	for(uint32_t i=0;i<menu->screenCount;i++)
	{
		const UI_ControlVisibility visibility=screen!=GAME_MENU_HIDDEN&&i==screenIndex?UI_CONTROL_VISIBLE:UI_CONTROL_HIDDEN;
		if(!UI_UpdateWindowVisibility(menu->ui, menu->screens[i].windowID, visibility))
			return false;
	}

	menu->screen=screen;
	menu->currentScreenIndex=screen==GAME_MENU_HIDDEN?UINT32_MAX:screenIndex;
	return true;
}

static bool GameMenu_IsBuiltinAction(const char *name)
{
	return strcmp(name, "quit")==0||strcmp(name, "resume")==0||strcmp(name, "back")==0;
}

static UIControlCallback GameMenu_GetActionCallback(GameMenu_t *menu, const char *name, void **userData)
{
	*userData=NULL;

	if(strcmp(name, "quit")==0)
		return GameMenu_Quit;
	if(strcmp(name, "resume")==0)
		return GameMenu_Resume;
	if(strcmp(name, "back")==0)
		return GameMenu_Back;

	for(uint32_t i=0;i<menu->actionCount;i++)
	{
		if(strcmp(name, menu->actions[i].name)==0)
		{
			*userData=&menu->actions[i];
			return GameMenu_InvokeAction;
		}
	}

	DBGPRINTF(DEBUG_ERROR, "Menu action '%s' has no registered callback.\n", name);
	return NULL;
}

static void GameMenu_InvokeAction(void *userData)
{
	const GameMenuRegisteredAction_t *action=userData;
	if(action&&action->callback)
		action->callback(action->userData);
}

static int32_t GameMenu_FindRuntimeScreen(const GameMenu_t *menu, const char *name)
{
	for(uint32_t i=0;i<menu->screenCount;i++)
	{
		if(strcmp(name, menu->screens[i].name)==0)
			return (int32_t)i;
	}

	return -1;
}

static bool GameMenu_IsSystemScreen(const GameMenu_t *menu, uint32_t screenIndex)
{
	return screenIndex==menu->mainScreenIndex||screenIndex==menu->pauseScreenIndex;
}

static UIControlCallback GameMenu_GetButtonCallback(GameMenu_t *menu, const GameMenuControlDescription_t *button, void **userData)
{
	const int32_t targetScreen=GameMenu_FindRuntimeScreen(menu, button->actionName);
	if(targetScreen>=0&&!GameMenu_IsSystemScreen(menu, (uint32_t)targetScreen))
	{
		*userData=&menu->screens[targetScreen];
		return GameMenu_OpenSubmenu;
	}

	return GameMenu_GetActionCallback(menu, button->actionName, userData);
}

static bool GameMenu_InitializeDescription(GameMenu_t *menu, UI_t *ui, const GameMenuDescription_t *description, GameMenuCallbacks_t callbacks)
{
	if(menu==NULL||ui==NULL||description==NULL||activeMenu!=NULL||ui->size.x<240.0f||ui->size.y<220.0f)
		return false;
	if(description->screenCount>GAME_MENU_MAX_SCREENS)
		return false;
	if(callbacks.actionCount>GAME_MENU_MAX_ACTIONS)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu action registration exceeds the limit of %u actions.\n", GAME_MENU_MAX_ACTIONS);
		return false;
	}
	if(callbacks.actionCount>0&&callbacks.actions==NULL)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu action registrations are missing their binding array.\n");
		return false;
	}

	*menu=(GameMenu_t)
	{
		.ui=ui,
		.callbacks=callbacks,
		.screen=GAME_MENU_HIDDEN,
		.currentScreenIndex=UINT32_MAX,
	};

	menu->callbacks.actions=NULL;
	menu->callbacks.actionCount=0;
	menu->screenCount=description->screenCount;
	const int32_t mainScreenIndex=GameMenu_FindScreen(description, "main");
	const int32_t pauseScreenIndex=GameMenu_FindScreen(description, "pause");
	if(mainScreenIndex<0||pauseScreenIndex<0)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu description must define main and pause screens.\n");
		return false;
	}

	menu->mainScreenIndex=(uint32_t)mainScreenIndex;
	menu->pauseScreenIndex=(uint32_t)pauseScreenIndex;
	for(uint32_t i=0;i<menu->screenCount;i++)
	{
		strncpy(menu->screens[i].name, description->screens[i].name, sizeof(menu->screens[i].name)-1);
		menu->screens[i].index=i;
		menu->screens[i].windowID=UINT32_MAX;
	}

	for(uint32_t i=0;i<callbacks.actionCount;i++)
	{
		const GameMenuActionBinding_t *binding=&callbacks.actions[i];
		if(binding->name==NULL||binding->name[0]=='\0'||strlen(binding->name)>=GAME_MENU_ACTION_NAME_CAPACITY||
		   binding->callback==NULL||GameMenu_IsBuiltinAction(binding->name))
		{
			DBGPRINTF(DEBUG_ERROR, "Invalid or reserved menu action registration at index %u.\n", i);
			return false;
		}

		for(uint32_t j=0;j<menu->screenCount;j++)
		{
			if(!GameMenu_IsSystemScreen(menu, j)&&strcmp(binding->name, menu->screens[j].name)==0)
			{
				DBGPRINTF(DEBUG_ERROR, "Menu action '%s' conflicts with a submenu name.\n", binding->name);
				return false;
			}
		}

		for(uint32_t j=0;j<i;j++)
		{
			if(strcmp(binding->name, menu->actions[j].name)==0)
			{
				DBGPRINTF(DEBUG_ERROR, "Duplicate menu action registration '%s'.\n", binding->name);
				return false;
			}
		}

		strncpy(menu->actions[i].name, binding->name, sizeof(menu->actions[i].name)-1);
		menu->actions[i].callback=binding->callback;
		menu->actions[i].userData=binding->userData;
		menu->actionCount++;
	}

	for(uint32_t i=0;i<menu->screenCount;i++)
	{
		const GameMenuScreenDescription_t *screen=&description->screens[i];
		for(uint32_t j=0;j<screen->controlCount;j++)
		{
			if(screen->controls[j].type!=GAME_MENU_CONTROL_BUTTON)
				continue;

			void *buttonUserData;
			if(GameMenu_GetButtonCallback(menu, &screen->controls[j], &buttonUserData)==NULL)
				return false;
		}
	}

	float panelHeights[GAME_MENU_MAX_SCREENS]={ 0 };
	for(uint32_t i=0;i<menu->screenCount;i++)
	{
		const GameMenuScreenDescription_t *screen=&description->screens[i];
		panelHeights[i]=GAME_MENU_HEADER_HEIGHT+(screen->hasDescription?GAME_MENU_DESCRIPTION_HEIGHT:0.0f)+
			(float)screen->controlCount*GAME_MENU_BUTTON_SPACING-14.0f;

		for(uint32_t j=0;j<screen->controlCount;j++)
		{
			const GameMenuControlDescription_t *control=&screen->controls[j];
			if(control->type==GAME_MENU_CONTROL_BUTTON)
				continue;

			for(uint32_t k=0;k<j;k++)
			{
				const GameMenuControlDescription_t *previous=&screen->controls[k];
				if(previous->type!=GAME_MENU_CONTROL_BUTTON&&strcmp(control->label, previous->label)==0)
				{
					DBGPRINTF(DEBUG_ERROR, "Duplicate menu setting label '%s' on screen '%s'.\n", control->label, screen->name);
					return false;
				}
			}
		}

		if(panelHeights[i]+36.0f>ui->size.y)
		{
			DBGPRINTF(DEBUG_ERROR, "Menu screen '%s' requires more vertical space than the UI provides.\n", screen->title);
			return false;
		}
	}

	const float panelWidth=fminf(GAME_MENU_WIDTH, ui->size.x-44.0f);
	const vec3 panelColor=Vec3(0.085f, 0.095f, 0.118f);
	const vec3 buttonColor=Vec3(0.150f, 0.170f, 0.210f);
	const vec3 primaryColor=Vec3(0.180f, 0.380f, 0.660f);
	const vec3 titleColor=Vec3(0.940f, 0.950f, 0.970f);
	const vec3 textColor=Vec3(0.600f, 0.640f, 0.710f);
	const float buttonX=GAME_MENU_PADDING;
	const vec2 buttonSize=Vec2(panelWidth-GAME_MENU_PADDING*2.0f, GAME_MENU_BUTTON_HEIGHT);
	const float centerX=panelWidth*0.5f;

	for(uint32_t screenIndex=0;screenIndex<menu->screenCount;screenIndex++)
	{
		const GameMenuScreenDescription_t *screen=&description->screens[screenIndex];
		const float panelHeight=panelHeights[screenIndex];
		const vec2 panelPosition=Vec2((ui->size.x-panelWidth)*0.5f, (ui->size.y+panelHeight)*0.5f-8.0f);

		// The built-in window title is left aligned at a fixed size, so leave it empty and add our own
		menu->screens[screenIndex].windowID=UI_AddWindow(ui, panelPosition, Vec2(panelWidth, panelHeight), panelColor, UI_CONTROL_HIDDEN, "");
		if(menu->screens[screenIndex].windowID==UINT32_MAX)
			return false;

		const uint32_t windowControlID=menu->screens[screenIndex].windowID;

		if(!GameMenu_AddLabel(ui, windowControlID, screen->title, GAME_MENU_TITLE_SIZE, buttonSize.x, centerX, -14.0f, titleColor))
			return false;

		if(screen->hasDescription&&
		   !GameMenu_AddLabel(ui, windowControlID, screen->description, GAME_MENU_TEXT_SIZE, buttonSize.x, centerX, -46.0f, textColor))
			return false;

		const float firstControlY=26.0f-GAME_MENU_HEADER_HEIGHT-GAME_MENU_BUTTON_HEIGHT-
			(screen->hasDescription?GAME_MENU_DESCRIPTION_HEIGHT:0.0f);

		uint32_t buttonIndex=0;
		for(uint32_t controlIndex=0;controlIndex<screen->controlCount;controlIndex++)
		{
			const GameMenuControlDescription_t *item=&screen->controls[controlIndex];
			const float controlY=firstControlY-(float)controlIndex*GAME_MENU_BUTTON_SPACING;

			if(item->type==GAME_MENU_CONTROL_CHECKBOX)
			{
				const float radius=(GAME_MENU_BUTTON_HEIGHT-4.0f)*0.5f;
				const float checkBoxX=buttonX+radius;
				const float checkBoxY=controlY+GAME_MENU_BUTTON_HEIGHT*0.5f;
				const uint32_t checkBoxID=UI_AddCheckBox(ui, Vec2(checkBoxX, checkBoxY), radius, primaryColor,
					UI_CONTROL_VISIBLE, item->label, item->checkBoxValue);
				if(checkBoxID==UINT32_MAX||!UI_WindowAddControl(ui, windowControlID, checkBoxID))
					return false;

				UI_Control_t *checkBox=UI_FindControlByID(ui, checkBoxID);
				if(checkBox==NULL)
					return false;
				const float labelWidth=buttonSize.x-radius*2.0f-24.0f;
				const float labelSize=GameMenu_FitTextSize(item->label, GAME_MENU_LABEL_SIZE, labelWidth);
				const uint32_t labelID=checkBox->checkBox.titleTextID;
				if(!UI_UpdateTextSize(ui, labelID, labelSize)||
				   !UI_UpdateTextPosition(ui, labelID, GameMenu_CenterText(item->label, labelSize,
					   buttonX+radius*2.0f+12.0f+labelWidth*0.5f, checkBoxY)))
					return false;

				GameMenu_SetControlZ(ui, checkBoxID, GAME_MENU_Z_ORDER+1);
				if(menu->screens[screenIndex].settingCount>=GAME_MENU_MAX_CONTROLS)
					return false;

				const uint32_t settingIndex=menu->screens[screenIndex].settingCount++;
				strncpy(menu->screens[screenIndex].settings[settingIndex].label, item->label,
					sizeof(menu->screens[screenIndex].settings[settingIndex].label)-1);
				menu->screens[screenIndex].settings[settingIndex].controlID=checkBoxID;
				menu->screens[screenIndex].settings[settingIndex].type=UI_CONTROL_CHECKBOX;
				continue;
			}

			if(item->type==GAME_MENU_CONTROL_SLIDER)
			{
				const uint32_t sliderID=UI_AddBarGraph(ui, Vec2(buttonX, controlY),
					buttonSize, primaryColor, UI_CONTROL_VISIBLE, "", UI_CONTROL_MODIFIABLE,
					UI_CONTROL_HORIZONTAL, item->slider.min, item->slider.max, item->slider.value);
				if(sliderID==UINT32_MAX||!UI_WindowAddControl(ui, windowControlID, sliderID))
					return false;

				GameMenu_SetControlZ(ui, sliderID, GAME_MENU_Z_ORDER+1);
				if(!GameMenu_AddLabel(ui, windowControlID, item->label, GAME_MENU_LABEL_SIZE, buttonSize.x,
					centerX, controlY+GAME_MENU_BUTTON_HEIGHT*0.5f, titleColor))
					return false;

				if(menu->screens[screenIndex].settingCount>=GAME_MENU_MAX_CONTROLS)
					return false;

				const uint32_t settingIndex=menu->screens[screenIndex].settingCount++;
				strncpy(menu->screens[screenIndex].settings[settingIndex].label, item->label,
					sizeof(menu->screens[screenIndex].settings[settingIndex].label)-1);
				menu->screens[screenIndex].settings[settingIndex].controlID=sliderID;
				menu->screens[screenIndex].settings[settingIndex].type=UI_CONTROL_BARGRAPH;
				continue;
			}

			const uint32_t currentButtonIndex=buttonIndex++;

			// Highlight the first button as the primary action, unless it leaves the screen or game
			const bool primary=currentButtonIndex==0&&strcmp(item->actionName, "quit")!=0&&strcmp(item->actionName, "back")!=0;

			void *actionUserData;
			UIControlCallback callback=GameMenu_GetButtonCallback(menu, item, &actionUserData);
			const uint32_t buttonID=UI_AddButtonWithUserData(ui, Vec2(buttonX, controlY), buttonSize, primary?primaryColor:buttonColor, UI_CONTROL_VISIBLE, item->label, callback, actionUserData);

			if(buttonID==UINT32_MAX||!UI_WindowAddControl(ui, windowControlID, buttonID))
				return false;

			// UI_AddButton scales labels to the button, resize them to a consistent size
			const UI_Control_t *control=UI_FindControlByID(ui, buttonID);
			if(control==NULL)
				return false;

			const uint32_t labelID=control->button.titleTextID;
			const float labelSize=GameMenu_FitTextSize(item->label, GAME_MENU_LABEL_SIZE, buttonSize.x-24.0f);
			UI_UpdateTextSize(ui, labelID, labelSize);
			UI_UpdateTextPosition(ui, labelID, GameMenu_CenterText(item->label, labelSize, buttonX+buttonSize.x*0.5f, controlY+buttonSize.y*0.5f));

			GameMenu_SetControlZ(ui, buttonID, GAME_MENU_Z_ORDER+1);
		}

		GameMenu_SetControlZ(ui, windowControlID, GAME_MENU_Z_ORDER);
	}

	activeMenu=menu;
	menu->navigationStackCount=0;
	if(!GameMenu_SetScreen(menu, GAME_MENU_MAIN, menu->mainScreenIndex))
	{
		activeMenu=NULL;
		return false;
	}

	return true;
}

static void GameMenu_SetDefaultButton(GameMenuScreenDescription_t *screen, uint32_t index, const char *label, const char *actionName)
{
	GameMenuControlDescription_t *button=&screen->controls[index];
	button->type=GAME_MENU_CONTROL_BUTTON;
	strncpy(button->label, label, sizeof(button->label)-1);
	strncpy(button->actionName, actionName, sizeof(button->actionName)-1);
	screen->buttonCount++;
	screen->controlCount++;
}

bool GameMenu_Init(GameMenu_t *menu, UI_t *ui, const char *title, GameMenuCallbacks_t callbacks)
{
	if(title==NULL)
		return false;

	GameMenuDescription_t description={ 0 };
	description.screenCount=2;
	for(uint32_t i=0;i<description.screenCount;i++)
	{
		description.screens[i].defined=true;
		description.screens[i].hasTitle=true;
	}

	strncpy(description.screens[0].name, "main", sizeof(description.screens[0].name)-1);
	strncpy(description.screens[1].name, "pause", sizeof(description.screens[1].name)-1);
	strncpy(description.screens[0].title, title, sizeof(description.screens[0].title)-1);
	strncpy(description.screens[1].title, "Paused", sizeof(description.screens[1].title)-1);

	GameMenu_SetDefaultButton(&description.screens[0], 0, "Quit", "quit");

	GameMenu_SetDefaultButton(&description.screens[1], 0, "Resume", "resume");
	GameMenu_SetDefaultButton(&description.screens[1], 1, "Quit", "quit");

	return GameMenu_InitializeDescription(menu, ui, &description, callbacks);
}

bool GameMenu_LoadDescription(GameMenu_t *menu, UI_t *ui, const char *filename, GameMenuCallbacks_t callbacks)
{
	if(menu==NULL||ui==NULL||filename==NULL||activeMenu!=NULL)
		return false;

	GameMenuDescription_t description={ 0 };
	if(!GameMenu_ReadDescription(filename, &description))
		return false;

	return GameMenu_InitializeDescription(menu, ui, &description, callbacks);
}

void GameMenu_Destroy(GameMenu_t *menu)
{
	if(menu==NULL)
		return;

	if(activeMenu==menu)
	{
		GameMenu_SetScreen(menu, GAME_MENU_HIDDEN, UINT32_MAX);
		activeMenu=NULL;
	}

	menu->ui=NULL;
	menu->screen=GAME_MENU_HIDDEN;
	menu->currentScreenIndex=UINT32_MAX;
	menu->navigationStackCount=0;
}

bool GameMenu_ShowMain(GameMenu_t *menu)
{
	if(!GameMenu_SetScreen(menu, GAME_MENU_MAIN, menu?menu->mainScreenIndex:UINT32_MAX))
		return false;

	menu->navigationStackCount=0;
	return true;
}

bool GameMenu_ShowPause(GameMenu_t *menu)
{
	if(menu==NULL||menu->ui==NULL||activeMenu!=menu)
		return false;

	if(menu->screen==GAME_MENU_PAUSE)
		return true;

	if(!GameMenu_SetScreen(menu, GAME_MENU_PAUSE, menu->pauseScreenIndex))
		return false;

	menu->navigationStackCount=0;
	if(menu->callbacks.onPause)
		menu->callbacks.onPause(menu->callbacks.userData);

	return true;
}

static bool GameMenu_OpenSubmenuIndex(GameMenu_t *menu, uint32_t screenIndex)
{
	if(menu==NULL||menu->ui==NULL||activeMenu!=menu||menu->screen==GAME_MENU_HIDDEN||
	   screenIndex>=menu->screenCount||GameMenu_IsSystemScreen(menu, screenIndex))
		return false;

	if(menu->navigationStackCount>=GAME_MENU_MAX_SUBMENU_DEPTH)
	{
		DBGPRINTF(DEBUG_ERROR, "Menu navigation exceeds the limit of %u nested submenus.\n", GAME_MENU_MAX_SUBMENU_DEPTH);
		return false;
	}

	menu->navigationStack[menu->navigationStackCount++]=menu->currentScreenIndex;
	if(!GameMenu_SetScreen(menu, GAME_MENU_SUBMENU, screenIndex))
	{
		menu->navigationStackCount--;
		return false;
	}

	return true;
}

bool GameMenu_ShowSubMenu(GameMenu_t *menu, const char *name)
{
	if(menu==NULL||name==NULL)
		return false;

	const int32_t screenIndex=GameMenu_FindRuntimeScreen(menu, name);
	if(screenIndex<0)
	{
		DBGPRINTF(DEBUG_ERROR, "Unknown menu submenu '%s'.\n", name);
		return false;
	}

	return GameMenu_OpenSubmenuIndex(menu, (uint32_t)screenIndex);
}

static bool GameMenu_GoBack(GameMenu_t *menu)
{
	if(menu==NULL||menu->screen!=GAME_MENU_SUBMENU||menu->navigationStackCount==0)
		return false;

	const uint32_t screenIndex=menu->navigationStack[--menu->navigationStackCount];
	GameMenuScreen_t screen=GAME_MENU_SUBMENU;
	if(screenIndex==menu->mainScreenIndex)
		screen=GAME_MENU_MAIN;
	else if(screenIndex==menu->pauseScreenIndex)
		screen=GAME_MENU_PAUSE;

	if(!GameMenu_SetScreen(menu, screen, screenIndex))
	{
		menu->navigationStackCount++;
		return false;
	}

	return true;
}

bool GameMenu_Hide(GameMenu_t *menu)
{
	if(!GameMenu_SetScreen(menu, GAME_MENU_HIDDEN, UINT32_MAX))
		return false;

	menu->navigationStackCount=0;
	return true;
}

bool GameMenu_HandleEscape(GameMenu_t *menu)
{
	if(menu==NULL)
		return false;

	if(menu->screen==GAME_MENU_SUBMENU)
		return GameMenu_GoBack(menu);

	if(menu->screen==GAME_MENU_PAUSE)
	{
		if(!GameMenu_Hide(menu))
			return false;

		if(menu->callbacks.onResume)
			menu->callbacks.onResume(menu->callbacks.userData);
		return true;
	}

	if(menu->screen==GAME_MENU_HIDDEN)
		return GameMenu_ShowPause(menu);

	return false;
}

GameMenuScreen_t GameMenu_GetScreen(const GameMenu_t *menu)
{
	return menu?menu->screen:GAME_MENU_HIDDEN;
}

static uint32_t GameMenu_FindSettingID(const GameMenu_t *menu, const char *screenName, const char *label, UI_ControlType type)
{
	if(menu==NULL||menu->ui==NULL||screenName==NULL||label==NULL)
		return UINT32_MAX;

	const int32_t screenIndex=GameMenu_FindRuntimeScreen(menu, screenName);
	if(screenIndex<0)
		return UINT32_MAX;

	const GameMenuRuntimeScreen_t *screen=&menu->screens[screenIndex];
	for(uint32_t i=0;i<screen->settingCount;i++)
	{
		if(screen->settings[i].type==type&&strcmp(screen->settings[i].label, label)==0)
			return screen->settings[i].controlID;
	}

	return UINT32_MAX;
}

bool GameMenu_GetCheckBoxValue(GameMenu_t *menu, const char *screenName, const char *label, bool *value)
{
	if(value==NULL)
		return false;

	const uint32_t controlID=GameMenu_FindSettingID(menu, screenName, label, UI_CONTROL_CHECKBOX);
	const UI_Control_t *control=UI_FindControlByID(menu?menu->ui:NULL, controlID);
	if(control==NULL||control->type!=UI_CONTROL_CHECKBOX)
		return false;

	*value=control->checkBox.value;
	return true;
}

bool GameMenu_SetCheckBoxValue(GameMenu_t *menu, const char *screenName, const char *label, bool value)
{
	const uint32_t controlID=GameMenu_FindSettingID(menu, screenName, label, UI_CONTROL_CHECKBOX);
	return UI_UpdateCheckBoxValue(menu?menu->ui:NULL, controlID, value);
}

bool GameMenu_GetSliderValue(GameMenu_t *menu, const char *screenName, const char *label, float *value)
{
	if(value==NULL)
		return false;

	const uint32_t controlID=GameMenu_FindSettingID(menu, screenName, label, UI_CONTROL_BARGRAPH);
	const UI_Control_t *control=UI_FindControlByID(menu?menu->ui:NULL, controlID);
	if(control==NULL||control->type!=UI_CONTROL_BARGRAPH)
		return false;

	*value=control->barGraph.value;
	return true;
}

bool GameMenu_SetSliderValue(GameMenu_t *menu, const char *screenName, const char *label, float value)
{
	if(!isfinite(value))
		return false;

	const uint32_t controlID=GameMenu_FindSettingID(menu, screenName, label, UI_CONTROL_BARGRAPH);
	const UI_Control_t *control=UI_FindControlByID(menu?menu->ui:NULL, controlID);
	if(control==NULL||control->type!=UI_CONTROL_BARGRAPH||
	   value<control->barGraph.min||value>control->barGraph.max)
		return false;

	return UI_UpdateBarGraphValue(menu->ui, controlID, value);
}

static void GameMenu_Quit(void *userData)
{
	(void)userData;
	if(activeMenu==NULL||!GameMenu_Hide(activeMenu))
		return;

	if(activeMenu->callbacks.onQuit)
		activeMenu->callbacks.onQuit(activeMenu->callbacks.userData);
}

static void GameMenu_Resume(void *userData)
{
	(void)userData;
	if(activeMenu==NULL||!GameMenu_Hide(activeMenu))
		return;

	if(activeMenu->callbacks.onResume)
		activeMenu->callbacks.onResume(activeMenu->callbacks.userData);
}

static void GameMenu_Back(void *userData)
{
	(void)userData;
	if(activeMenu)
		GameMenu_GoBack(activeMenu);
}

static void GameMenu_OpenSubmenu(void *userData)
{
	const GameMenuRuntimeScreen_t *screen=userData;
	if(activeMenu&&screen)
		GameMenu_OpenSubmenuIndex(activeMenu, screen->index);
}
