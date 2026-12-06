/* ga_android.h — preparo no Android: copia os assets do APK para o
 * armazenamento do app (1a abertura) e entra nessa pasta. */
#ifndef GA_ANDROID_H
#define GA_ANDROID_H
#ifdef __ANDROID__
int ga_android_prepare(void);
#endif
#endif
