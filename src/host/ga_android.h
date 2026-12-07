/* ga_android.h — prepare on Android: copy the APK assets to the app's storage (1st opening) and enter that folder. */
#ifndef GA_ANDROID_H
#define GA_ANDROID_H
#ifdef __ANDROID__
int ga_android_prepare(void);
#endif
#endif
