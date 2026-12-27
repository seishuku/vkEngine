#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>
#include <unistd.h>
#include <time.h>
#include "../../camera/camera.h"
#include "../../input/input.h"
#include "../../math/math.h"
#include "../../system/system.h"
#include "../../utils/config.h"
#include "../../utils/event.h"
#include "../../utils/list.h"
#include "../../vr/vr.h"
#include "../../vulkan/vulkan.h"
#include "../../engine.h"
#include "../../render.h"

MemZone_t *zone;

bool isDone=false;
bool toggleFullscreen=true;
float fps=0.0f, fDeltaTime=0.0f, fTime=0.0f;

void MainLoop(void);
bool Init(void);
void RecreateSwapchain(void);
void Destroy(void);

double GetClock(void)
{
	struct timespec ts;

	if(!clock_gettime(CLOCK_MONOTONIC, &ts))
		return ts.tv_sec+(double)ts.tv_nsec/1000000000.0;

	return 0.0;
}

// Gamepad is not implemented yet
void Input_PlatformInit(void) {}
void Input_PlatformDestroy(void) {}
void Input_Platform_Update(void) {}

static bool captured=false;

static void CaptureMouse(bool capture)
{
	if(capture==captured)
		return;

	captured=capture;
	CGAssociateMouseAndMouseCursorPosition(!capture);

	if(capture)
		[NSCursor hide];
	else
		[NSCursor unhide];
}

@interface AppDelegate : NSObject <NSWindowDelegate>
@end

@implementation AppDelegate
- (BOOL)windowShouldClose:(NSWindow *)sender { isDone=true; return NO; }
- (void)windowDidBecomeKey:(NSNotification *)n { CaptureMouse(true); }
- (void)windowDidResignKey:(NSNotification *)n { CaptureMouse(false); }
@end

static Keycodes_t ConvertKey(NSEvent *event)
{
	switch(event.keyCode)
	{
		case 36: return KB_ENTER;		case 48: return KB_TAB;
		case 49: return KB_SPACE;		case 51: return KB_BACKSPACE;
		case 53: return KB_ESCAPE;		case 117: return KB_DEL;
		case 115: return KB_HOME;		case 119: return KB_END;
		case 116: return KB_PAGE_UP;	case 121: return KB_PAGE_DOWN;
		case 123: return KB_LEFT;		case 124: return KB_RIGHT;
		case 125: return KB_DOWN;		case 126: return KB_UP;
		case 122: return KB_F1;			case 120: return KB_F2;
		case 99: return KB_F3;			case 118: return KB_F4;
		case 96: return KB_F5;			case 97: return KB_F6;
		case 98: return KB_F7;			case 100: return KB_F8;
		case 101: return KB_F9;			case 109: return KB_F10;
		case 103: return KB_F11;		case 111: return KB_F12;
		case 50: return KB_GRAVE_ACCENT;
	}

	NSString *chars=event.charactersIgnoringModifiers;

	if(chars.length==0)
		return KB_UNKNOWN;

	unichar c=[chars characterAtIndex:0];

	if(c>='a'&&c<='z')
		return (Keycodes_t)(c-'a'+'A');

	if((c>='A'&&c<='Z')||(c>='0'&&c<='9'))
		return (Keycodes_t)c;

	switch(c)
	{
		case '\'': return KB_APOSTROPHE;	case ',': return KB_COMMA;
		case '-': return KB_MINUS;			case '.': return KB_PERIOD;
		case '/': return KB_SLASH;			case ';': return KB_SEMICOLON;
		case '=': return KB_EQUAL;			case '[': return KB_LEFT_BRACKET;
		case '\\': return KB_BACKSLASH;		case ']': return KB_RIGHT_BRACKET;
		default: return KB_UNKNOWN;
	}
}

static void ModifierKey(NSEvent *event)
{
	static const struct { unsigned short key; NSUInteger mask; Keycodes_t code; } mods[]=
	{
		{ 56, 0x0002, KB_LSHIFT },	{ 60, 0x0004, KB_RSHIFT },
		{ 59, 0x0001, KB_LCTRL },	{ 62, 0x2000, KB_RCTRL },
		{ 58, 0x0020, KB_LALT },	{ 61, 0x0040, KB_RALT },
		{ 55, 0x0008, KB_LSUPER },	{ 54, 0x0010, KB_RSUPER },
	};

	for(size_t i=0;i<sizeof(mods)/sizeof(mods[0]);i++)
	{
		if(mods[i].key==event.keyCode)
			Input_OnKeyEvent(mods[i].code, (event.modifierFlags&mods[i].mask)!=0);
	}
}

static void MouseButton(MouseEvent_t *mouse, uint32_t mask, bool pressed)
{
	if(pressed)
		mouse->button|=mask;
	else
		mouse->button&=~mask;

	Input_OnMouseButtonEvent(mouse, pressed);
}

static void PumpEvents(void)
{
	static MouseEvent_t mouse={ 0, 0, 0, 0 };
	NSEvent *event;

	while((event=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES]))
	{
		switch(event.type)
		{
			case NSEventTypeKeyDown:
				if((event.modifierFlags&NSEventModifierFlagCommand)&&event.keyCode==12) // Cmd+Q
					isDone=true;
				else
					Input_OnKeyEvent(ConvertKey(event), true);
				continue; // don't forward, avoids the system beep

			case NSEventTypeKeyUp:
				Input_OnKeyEvent(ConvertKey(event), false);
				continue;

			case NSEventTypeFlagsChanged:
				ModifierKey(event);
				break;

			case NSEventTypeMouseMoved:
			case NSEventTypeLeftMouseDragged:
			case NSEventTypeRightMouseDragged:
			case NSEventTypeOtherMouseDragged:
				if(captured)
				{
					mouse.dx=event.deltaX;
					mouse.dy=-event.deltaY;
					Input_OnMouseEvent(&mouse);
				}
				break;

			case NSEventTypeLeftMouseDown:	MouseButton(&mouse, MOUSE_BUTTON_1, true); break;
			case NSEventTypeLeftMouseUp:	MouseButton(&mouse, MOUSE_BUTTON_1, false); break;
			case NSEventTypeRightMouseDown:	MouseButton(&mouse, MOUSE_BUTTON_2, true); break;
			case NSEventTypeRightMouseUp:	MouseButton(&mouse, MOUSE_BUTTON_2, false); break;
			case NSEventTypeOtherMouseDown:	MouseButton(&mouse, MOUSE_BUTTON_3, true); break;
			case NSEventTypeOtherMouseUp:	MouseButton(&mouse, MOUSE_BUTTON_3, false); break;
			default: break;
		}

		[NSApp sendEvent:event];
	}
}

static void EventLoop(void)
{
	while(!isDone)
	{
		@autoreleasepool
		{
		PumpEvents();

		static float avgfps=0.0f;

		double StartTime=GetClock();
		Input_Update();
		MainLoop();

		fDeltaTime=(float)(GetClock()-StartTime);
		fTime+=fDeltaTime;
		avgfps+=1.0f/fDeltaTime;

		// Average over 100 frames
		static uint32_t Frames=0;
		if(Frames++>100)
		{
			fps=avgfps/Frames;
			avgfps=0.0f;
			Frames=0;
		}
		}
	}
}

int main(int argc, char **argv)
{
	@autoreleasepool
	{
		// In a .app, run from Resources and log to ~/vkEngine.log when launched from Finder
		NSString *resources=NSBundle.mainBundle.resourcePath;

		if([NSBundle.mainBundle.bundlePath hasSuffix:@".app"])
			chdir(resources.fileSystemRepresentation);

		if(!isatty(STDERR_FILENO))
			freopen([NSHomeDirectory() stringByAppendingPathComponent:@"vkEngine.log"].fileSystemRepresentation, "w", stderr);

		DBGPRINTF(DEBUG_INFO, "Allocating zone memory (%dMiB)...\n", MEMZONE_SIZE/1024/1024);
		zone=Zone_Init(MEMZONE_SIZE);

		if(zone==NULL||!Config_ReadINI(&config, "config.ini"))
		{
			DBGPRINTF(DEBUG_ERROR, "Zone allocation or config.ini failed.\n");
			return -1;
		}

		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

		AppDelegate *delegate=[AppDelegate new];
		NSWindow *window=[[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, config.windowWidth, config.windowHeight)
			styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable
			backing:NSBackingStoreBuffered defer:NO];
		window.title=@"vkEngine";
		window.releasedWhenClosed=NO;
		window.delegate=delegate;
		window.acceptsMouseMovedEvents=YES;

		// 1x scale: swapchain size matches window points
		CAMetalLayer *layer=[CAMetalLayer layer];
		layer.contentsScale=1.0;
		window.contentView.layer=layer;
		window.contentView.wantsLayer=YES;
		vkContext.metalLayer=(__bridge void *)layer;

		[window center];
		[NSApp finishLaunching];

		XruExtensionRequirements_t extensionRequirements;

		DBGPRINTF(DEBUG_INFO, "Initializing VR system...\n");
		if(!xruInitSystem(&xrContext, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY, &extensionRequirements))
		{
			DBGPRINTF(DEBUG_ERROR, "...failed, disabling VR support.\n");
			config.isVR=false;
		}
		else
			config.isVR=true;

		uint32_t instanceExtensionCount=0;
		const char **instanceExtensions=xruSplitExtensionString(extensionRequirements.instanceExtensions, &instanceExtensionCount);

		DBGPRINTF(DEBUG_INFO, "Creating Vulkan Instance...\n");
		if(!vkuCreateInstance(&vkInstance, instanceExtensions, instanceExtensionCount))
		{
			DBGPRINTF(DEBUG_ERROR, "...failed.\n");
			return -1;
		}

		uint32_t deviceExtensionCount=0;
		const char **deviceExtensions=xruSplitExtensionString(extensionRequirements.deviceExtensions, &deviceExtensionCount);

		vkContext.deviceIndex=config.deviceIndex;

		DBGPRINTF(DEBUG_INFO, "Creating Vulkan Context...\n");
		if(!vkuCreateContext(vkInstance, &vkContext, deviceExtensions, deviceExtensionCount))
		{
			DBGPRINTF(DEBUG_ERROR, "...failed.\n");
			return -1;
		}

		if(extensionRequirements.instanceExtensions)
			Zone_Free(zone, extensionRequirements.instanceExtensions);

		if(instanceExtensions)
			Zone_Free(zone, instanceExtensions);

		if(extensionRequirements.deviceExtensions)
			Zone_Free(zone, extensionRequirements.deviceExtensions);

		if(deviceExtensions)
			Zone_Free(zone, deviceExtensions);

		DBGPRINTF(DEBUG_INFO, "Creating Vulkan Swapchain...\n");
		if(!vkuCreateSwapchain(&vkContext, &swapchain, config.vsync))
		{
			DBGPRINTF(DEBUG_ERROR, "...failed.\n");
			return -1;
		}
		else
		{
			config.renderWidth=swapchain.extent.width;
			config.renderHeight=swapchain.extent.height;
		}

		if(config.isVR)
		{
			DBGPRINTF(DEBUG_INFO, "Initializing VR...\n");
			if(!xruInit(&xrContext, vkInstance, &vkContext))
			{
				DBGPRINTF(DEBUG_ERROR, "\t...failed, turning off VR support.\n");
				config.isVR=false;
			}
			else
			{
				config.renderWidth=xrContext.swapchain[0].extent.width;
				config.renderHeight=xrContext.swapchain[0].extent.height;
				config.windowWidth=config.renderWidth;
				config.windowHeight=config.renderHeight;
			}
		}

		DBGPRINTF(DEBUG_INFO, "Initializing Vulkan resources...\n");
		if(!Init())
		{
			DBGPRINTF(DEBUG_ERROR, "\t...failed.\n");
			return -1;
		}

		[window makeKeyAndOrderFront:nil];
		[NSApp activateIgnoringOtherApps:YES];

		DBGPRINTF(DEBUG_INFO, "Starting main loop.\n");
		EventLoop();

		CaptureMouse(false);
		Destroy();
		vkuDestroyContext(vkInstance, &vkContext);
		vkuDestroyInstance(vkInstance);
		Zone_Destroy(zone);
	}

	return 0;
}
