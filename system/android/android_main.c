#include <android/log.h>
#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "android_native_app_glue.h"
#include "../../input/input.h"
#include "../../math/math.h"
#include "../../system/memzone.h"
#include "../../system/system.h"
#include "../../utils/config.h"
#include "../../utils/event.h"
#include "../../vr/vr.h"
#include "../../vulkan/vulkan.h"
#include "../../../engine.h"
#include "../../../render.h"

MemZone_t *zone;

bool isDone=false;

float fps=0.0f, fDeltaTime=0.0f, fTime=0.0;

static const float scale=0.5f;

struct
{
	bool running;
	bool initialized;
	bool hasWindow;
	bool resumed;
	bool focused;
	struct android_app *app;
} appState;

#define MAX_TOUCHES 4

static int32_t touchID[MAX_TOUCHES]={ -1, -1, -1, -1 };

void MainLoop(void);
bool Init(void);
void RecreateSwapchain(void);
void Destroy(void);

static void UpdateRunningState(void)
{
	appState.running=appState.initialized&&appState.hasWindow&&appState.resumed&&appState.focused;
}

static void Shutdown(void)
{
	appState.running=false;

	if(!appState.initialized)
		return;

	DBGPRINTF(DEBUG_INFO, "Shutting down...\n");
	Destroy();
	vkuDestroyContext(vkInstance, &vkContext);
	vkuDestroyInstance(vkInstance);

	DBGPRINTF(DEBUG_WARNING, "Zone remaining block list:\n");
	Zone_Print(zone);
	Zone_Destroy(zone);
	zone=NULL;
	appState.initialized=false;
}

double GetClock(void)
{
	struct timespec ts;

	if(!clock_gettime(CLOCK_MONOTONIC, &ts))
		return ts.tv_sec+(double)ts.tv_nsec/1000000000.0;

	return 0.0;
}

static Keycodes_t ConvertKeymap(int32_t code)
{
	switch(code)
	{
		case AKEYCODE_DEL:				return KB_BACKSPACE;			break;	// Backspace
		case AKEYCODE_TAB:				return KB_TAB;					break;	// Tab
		case AKEYCODE_ENTER:			return KB_ENTER;				break;	// Enter
		case AKEYCODE_BREAK:			return KB_PAUSE;				break;	// Pause
		case AKEYCODE_CAPS_LOCK:		return KB_CAPS_LOCK;			break;	// Caps Lock
		case AKEYCODE_ESCAPE:			return KB_ESCAPE;				break;	// Esc
		case AKEYCODE_PAGE_UP:			return KB_PAGE_UP;				break;	// Page Up
		case AKEYCODE_PAGE_DOWN:		return KB_PAGE_DOWN;			break;	// Page Down
		case AKEYCODE_MOVE_END:			return KB_END;					break;	// End
		case AKEYCODE_MOVE_HOME:		return KB_HOME;					break;	// Home
		case AKEYCODE_DPAD_LEFT:		return KB_LEFT;					break;	// Left
		case AKEYCODE_DPAD_UP:			return KB_UP;					break;	// Up
		case AKEYCODE_DPAD_RIGHT:		return KB_RIGHT;				break;	// Right
		case AKEYCODE_DPAD_DOWN:		return KB_DOWN;					break;	// Down
		case AKEYCODE_SYSRQ:			return KB_PRINT_SCREEN;			break;	// Prnt Scrn
		case AKEYCODE_INSERT:			return KB_INSERT;				break;	// Insert
		case AKEYCODE_FORWARD_DEL:		return KB_DEL;					break;	// Delete
		case AKEYCODE_META_LEFT:		return KB_LSUPER;				break;	// Left Windows?
		case AKEYCODE_META_RIGHT:		return KB_RSUPER;				break;	// Right Windows?
		case AKEYCODE_MENU:				return KB_MENU;					break;	// Application
		case AKEYCODE_NUMPAD_0:			return KB_NP_0;					break;	// Num 0
		case AKEYCODE_NUMPAD_1:			return KB_NP_1;					break;	// Num 1
		case AKEYCODE_NUMPAD_2:			return KB_NP_2;					break;	// Num 2
		case AKEYCODE_NUMPAD_3:			return KB_NP_3;					break;	// Num 3
		case AKEYCODE_NUMPAD_4:			return KB_NP_4;					break;	// Num 4
		case AKEYCODE_NUMPAD_5:			return KB_NP_5;					break;	// Num 5
		case AKEYCODE_NUMPAD_6:			return KB_NP_6;					break;	// Num 6
		case AKEYCODE_NUMPAD_7:			return KB_NP_7;					break;	// Num 7
		case AKEYCODE_NUMPAD_8:			return KB_NP_8;					break;	// Num 8
		case AKEYCODE_NUMPAD_9:			return KB_NP_9;					break;	// Num 9
		case AKEYCODE_NUMPAD_MULTIPLY:	return KB_NP_MULTIPLY;			break;	// Num *
		case AKEYCODE_NUMPAD_ADD:		return KB_NP_ADD;				break;	// Num +
		case AKEYCODE_NUMPAD_SUBTRACT:	return KB_NP_SUBTRACT;			break;	// Num -
		case AKEYCODE_NUMPAD_DOT:		return KB_NP_DECIMAL;			break;	// Num Del
		case AKEYCODE_NUMPAD_DIVIDE:	return KB_NP_DIVIDE;			break;	// Num /
		case AKEYCODE_F1:				return KB_F1;					break;	// F1
		case AKEYCODE_F2:				return KB_F2;					break;	// F2
		case AKEYCODE_F3:				return KB_F3;					break;	// F3
		case AKEYCODE_F4:				return KB_F4;					break;	// F4
		case AKEYCODE_F5:				return KB_F5;					break;	// F5
		case AKEYCODE_F6:				return KB_F6;					break;	// F6
		case AKEYCODE_F7:				return KB_F7;					break;	// F7
		case AKEYCODE_F8:				return KB_F8;					break;	// F8
		case AKEYCODE_F9:				return KB_F9;					break;	// F9
		case AKEYCODE_F10:				return KB_F10;					break;	// F10
		case AKEYCODE_F11:				return KB_F11;					break;	// F11
		case AKEYCODE_F12:				return KB_F12;					break;	// F12
		case AKEYCODE_NUM_LOCK:			return KB_NUM_LOCK;				break;	// Num Lock
		case AKEYCODE_SCROLL_LOCK:		return KB_SCROLL_LOCK;			break;	// Scroll Lock
		case AKEYCODE_SHIFT_LEFT:		return KB_LSHIFT;				break;	// Shift
		case AKEYCODE_SHIFT_RIGHT:		return KB_RSHIFT;				break;	// Right Shift
		case AKEYCODE_CTRL_LEFT:		return KB_LCTRL;				break;	// Left control
		case AKEYCODE_CTRL_RIGHT:		return KB_RCTRL;				break;	// Right control
		case AKEYCODE_ALT_LEFT:			return KB_LALT;					break;	// Left alt
		case AKEYCODE_ALT_RIGHT:		return KB_RALT;					break;	// Left alt
		default:						return code-AKEYCODE_A+'A';		break;	// All others
	}

	return KB_UNKNOWN;
}

static int32_t app_handle_input(struct android_app *app, AInputEvent *event)
{
	switch(AInputEvent_getType(event))
	{
		case AINPUT_EVENT_TYPE_MOTION:
		{
			int32_t action=AMotionEvent_getAction(event);
			size_t pointerIndex=(action&AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)>>AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
			int32_t pointerId=AMotionEvent_getPointerId(event, pointerIndex);

			switch(action&AMOTION_EVENT_ACTION_MASK)
			{
				case AMOTION_EVENT_ACTION_DOWN:
				case AMOTION_EVENT_ACTION_POINTER_DOWN:
				{
					for(int i=0;i<MAX_TOUCHES;i++)
					{
						if(touchID[i]==-1)
						{
							touchID[i]=pointerId;

							MouseEvent_t ev=
							{
								.dx=(int32_t)					  (AMotionEvent_getX(event, pointerIndex)),
								.dy=(int32_t)(config.windowHeight-(AMotionEvent_getY(event, pointerIndex))),
								.dz=0,
								.button=MOUSE_TOUCH1<<i
							};
							Input_OnMouseButtonEvent(&ev, true);
							break;
						}
					}

					break;
				}

				case AMOTION_EVENT_ACTION_MOVE:
				{
			        for(int p=0;p<AMotionEvent_getPointerCount(event);p++)
			        {
				        int32_t pid=AMotionEvent_getPointerId(event, p);

						for(int i=0;i<MAX_TOUCHES;i++)
				        {
					        if(touchID[i]==pid)
					        {
								MouseEvent_t ev=
								{
						            .dx=(int32_t)					  (AMotionEvent_getX(event, p)),
						            .dy=(int32_t)(config.windowHeight-(AMotionEvent_getY(event, p))),
						            .dz=0,
						            .button=MOUSE_TOUCH1<<i
								};

								Input_OnMouseEvent(&ev);
						        break;
					        }
				        }
			        }
			        break;
		        }

				case AMOTION_EVENT_ACTION_UP:
				case AMOTION_EVENT_ACTION_POINTER_UP:
				{
					for(int i=0;i<MAX_TOUCHES;i++)
			        {
				        if(touchID[i]==pointerId)
				        {
							MouseEvent_t ev=
							{
								.dx=(int32_t)					  (AMotionEvent_getX(event, pointerIndex)),
								.dy=(int32_t)(config.windowHeight-(AMotionEvent_getY(event, pointerIndex))),
								.dz=0,
								.button=MOUSE_TOUCH1<<i
							};
							Input_OnMouseButtonEvent(&ev, false);
							touchID[i]=-1;
					        break;
				        }
			        }
			        break;
				}
		        
				case AMOTION_EVENT_ACTION_CANCEL:
		        {
			        for(int i=0;i<MAX_TOUCHES;i++)
			        {
				        if(touchID[i]!=-1)
				        {
							MouseEvent_t ev=
							{
								.dx=(int32_t)					  (AMotionEvent_getX(event, pointerIndex)),
								.dy=(int32_t)(config.windowHeight-(AMotionEvent_getY(event, pointerIndex))),
								.dz=0,
								.button=MOUSE_TOUCH1<<i
							};
							Input_OnMouseButtonEvent(&ev, false);
					        touchID[i]=-1;
				        }
			        }
			        break;
		        }
		        }

		    break;
		}

		case AINPUT_EVENT_TYPE_KEY:
		{
			uint32_t KeyCode=AKeyEvent_getKeyCode(event);
			Keycodes_t code=ConvertKeymap(KeyCode);

			switch(AKeyEvent_getAction(event))
			{
				case AKEY_EVENT_ACTION_DOWN:
					Input_OnKeyEvent(code, true);
					break;

				case AKEY_EVENT_ACTION_UP:
					Input_OnKeyEvent(code, false);
					break;
			}
			break;
		}

		default:
			break;
	}

	return 0;
}

static void app_handle_cmd(struct android_app *app, int32_t cmd)
{
	switch(cmd)
	{
		case APP_CMD_INIT_WINDOW:
			appState.hasWindow=true;
			vkContext.window=app->window;

			if(appState.initialized)
			{
				UpdateRunningState();

				ANativeWindow_setBuffersGeometry(app->window, config.windowWidth, config.windowHeight, 0);
				vkDeviceWaitIdle(vkContext.device);

				VkSurfaceKHR newSurface=VK_NULL_HANDLE;

				if(vkCreateAndroidSurfaceKHR(vkInstance, &(VkAndroidSurfaceCreateInfoKHR)
				{
					.sType=VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
					.pNext=NULL,
					.flags=0,
					.window=vkContext.window,
				}, VK_NULL_HANDLE, &newSurface)!=VK_SUCCESS)
				{
					DBGPRINTF(DEBUG_ERROR, "vkCreateAndroidSurfaceKHR failed.\n");
					break;
				}

				vkDestroySurfaceKHR(vkInstance, vkContext.surface, VK_NULL_HANDLE);
				vkContext.surface=newSurface;
	
				vkDestroySwapchainKHR(vkContext.device, swapchain.swapchain, VK_NULL_HANDLE);
				swapchain.swapchain=VK_NULL_HANDLE;

				DBGPRINTF(DEBUG_ERROR, "New window surface... Rebuilding swapchain.\n");
				RenderRecreateSwapchain();
				break;
			}

			DBGPRINTF(DEBUG_INFO, "Allocating zone memory (%dMiB)...\n", MEMZONE_SIZE/1024/1024);
			zone=Zone_Init(MEMZONE_SIZE);

			if(zone==NULL)
			{
				DBGPRINTF(DEBUG_ERROR, "\t...zone allocation failed!\n");
				appState.app->destroyRequested=true;
				ANativeActivity_finish(app->activity);
				return;
			}

			if(!Config_ReadINI(&config, "config.ini"))
			{
				DBGPRINTF(DEBUG_ERROR, "Unable to read config.ini.\n");
				return;
			}

			config.windowWidth=(uint32_t)ANativeWindow_getWidth(app->window);
			config.windowHeight=(uint32_t)ANativeWindow_getHeight(app->window);
			DBGPRINTF(DEBUG_ERROR, "Window size: %dx%d\n", config.windowWidth, config.windowHeight);
			ANativeWindow_setBuffersGeometry(app->window, config.windowWidth, config.windowHeight, 0);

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
				appState.app->destroyRequested=true;
				ANativeActivity_finish(app->activity);
				return;
			}

			uint32_t deviceExtensionCount=0;
			const char **deviceExtensions=xruSplitExtensionString(extensionRequirements.deviceExtensions, &deviceExtensionCount);

			vkContext.deviceIndex=config.deviceIndex;
		
			DBGPRINTF(DEBUG_INFO, "Creating Vulkan Context...\n");
			if(!vkuCreateContext(vkInstance, &vkContext, deviceExtensions, deviceExtensionCount))
			{
				DBGPRINTF(DEBUG_ERROR, "...failed.\n");
				appState.app->destroyRequested=true;
				ANativeActivity_finish(app->activity);
				return;
			}

			if(extensionRequirements.instanceExtensions)
				Zone_Free(zone, extensionRequirements.instanceExtensions);

			if(instanceExtensions)
				Zone_Free(zone, instanceExtensions);

			if(extensionRequirements.deviceExtensions)
				Zone_Free(zone, extensionRequirements.deviceExtensions);

			if(deviceExtensions)
				Zone_Free(zone, deviceExtensions);

			DBGPRINTF(DEBUG_INFO, "Creating swapchain...\n");
			if(!vkuCreateSwapchain(&vkContext, &swapchain, config.vsync))
			{
				DBGPRINTF(DEBUG_ERROR, "\t...create swapchain failed.\n");
				appState.app->destroyRequested=true;
				ANativeActivity_finish(app->activity);
				return;
			}
			else
			{
				config.renderWidth=(uint32_t)((float)swapchain.extent.width*scale);
				config.renderHeight=(uint32_t)((float)swapchain.extent.height*scale);
			}

			DBGPRINTF(DEBUG_ERROR, "Render size: %dx%d\n", config.renderWidth, config.renderHeight);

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
					config.windowWidth=xrContext.uiSwapchain.extent.width;
					config.windowHeight=xrContext.uiSwapchain.extent.height;

					config.renderWidth=xrContext.swapchain[0].extent.width;
					config.renderHeight=xrContext.swapchain[0].extent.height;
				}
			}

			DBGPRINTF(DEBUG_INFO, "Init...\n");
			if(!Init())
			{
				DBGPRINTF(DEBUG_ERROR, "\t...init failed.\n");
				appState.app->destroyRequested=true;
				ANativeActivity_finish(app->activity);
				return;
			}

			DBGPRINTF(DEBUG_WARNING, "\nCurrent system zone memory allocations:\n");
			Zone_Print(zone);

			DBGPRINTF(DEBUG_INFO, "\nStarting main loop.\n");
			appState.initialized=true;
			UpdateRunningState();
			break;

		case APP_CMD_SAVE_STATE:
			break;

		case APP_CMD_TERM_WINDOW:
			appState.hasWindow=false;
			UpdateRunningState();
			break;

		case APP_CMD_RESUME:
			appState.resumed=true;
			UpdateRunningState();
			break;

		case APP_CMD_PAUSE:
		case APP_CMD_STOP:
			appState.resumed=false;
			UpdateRunningState();
			break;

		case APP_CMD_START:
			break;

		case APP_CMD_DESTROY:
			Shutdown();
			break;

	    case APP_CMD_WINDOW_RESIZED:
	    case APP_CMD_CONFIG_CHANGED:
			if(appState.initialized&&appState.hasWindow)
				RenderRecreateSwapchain();
		    break;

	    case APP_CMD_LOST_FOCUS:
			appState.focused=false;
			UpdateRunningState();
			break;

		case APP_CMD_GAINED_FOCUS:
			appState.focused=true;
			UpdateRunningState();
			break;
	}
}

extern AAssetManager *android_asset_manager;

void android_main(struct android_app *app)
{
	JNIEnv *env=NULL;
    (*app->activity->vm)->AttachCurrentThread(app->activity->vm, &env, NULL);

	memset(&appState, 0, sizeof(appState));

	app->userData=&appState;
	app->onAppCmd=app_handle_cmd;
	app->onInputEvent=app_handle_input;

	appState.app=app;

	android_asset_manager=app->activity->assetManager;

	PFN_xrInitializeLoaderKHR xrInitializeLoaderKHR=XR_NULL_HANDLE;
	xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *)&xrInitializeLoaderKHR);

	if(xrInitializeLoaderKHR!=NULL)
	{
		XrLoaderInitInfoAndroidKHR loaderInitializeInfoAndroid=
		{
			.type=XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR,
			.applicationVM=app->activity->vm,
			.applicationContext=app->activity->clazz
		};
		xrInitializeLoaderKHR((XrLoaderInitInfoBaseHeaderKHR *)&loaderInitializeInfoAndroid);
	}

	while(1)
	{
		int ident, events;
		struct android_poll_source *source;

		while((ident=ALooper_pollOnce(appState.running?0:-1, NULL, &events, (void **)&source))>=0)
		{
			// Process this event.
			if(source!=NULL)
				source->process(app, source);

			// Check if we are exiting.
			if(app->destroyRequested!=0)
				return;
		}

		if(isDone)
			ANativeActivity_finish(appState.app->activity);

		if(appState.running&&appState.initialized)
		{
			static float avgfps=0.0f;

			double StartTime=GetClock();

			Input_Update();
			MainLoop();

			fDeltaTime=(float)(GetClock()-StartTime);
			fTime+=fDeltaTime;

			avgfps+=1.0f/fDeltaTime;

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
