/* Changed for iGameCX. */
#ifndef VKD3D_D3D9_H
#define VKD3D_D3D9_H

#ifdef _WIN32
# include <d3d9.h>
#else

# include <vkd3d_windows.h>
# include <vkd3d_dxgibase.h>
# include <vkd3d_d3dcommon.h>

# ifndef __MSABI_LONG
#  define __MSABI_LONG(x) x##L
# endif

 
# ifndef MAKE_HRESULT
#  define MAKE_HRESULT(sev, fac, code) \
      ((HRESULT)(((unsigned long)(sev) << 31) | ((unsigned long)(fac) << 16) | ((unsigned long)(code))))
# endif

 
# ifndef DUMMYUNIONNAME
#  define DUMMYUNIONNAME
#  define DUMMYUNIONNAME1
#  define DUMMYUNIONNAME2
#  define DUMMYUNIONNAME3
#  define DUMMYUNIONNAME4
#  define DUMMYUNIONNAME5
#  define DUMMYUNIONNAME6
#  define DUMMYUNIONNAME7
#  define DUMMYUNIONNAME8
#  define DUMMYUNIONNAME9
# endif
# ifndef DUMMYSTRUCTNAME
#  define DUMMYSTRUCTNAME
#  define DUMMYSTRUCTNAME1
#  define DUMMYSTRUCTNAME2
#  define DUMMYSTRUCTNAME3
#  define DUMMYSTRUCTNAME4
#  define DUMMYSTRUCTNAME5
# endif

 
# if defined(__cplusplus) && !defined(CINTERFACE)
#  define STDMETHOD(m)             virtual HRESULT STDMETHODCALLTYPE m
#  define STDMETHOD_(t,m)          virtual t STDMETHODCALLTYPE m
#  define PURE                     = 0
#  define THIS_
#  define THIS                     void
#  define DECLARE_INTERFACE(i)     struct i
#  define DECLARE_INTERFACE_(i,b)  struct i : public b
# else
#  define STDMETHOD(m)             HRESULT (STDMETHODCALLTYPE *m)
#  define STDMETHOD_(t,m)          t (STDMETHODCALLTYPE *m)
#  define PURE
#  define THIS_                    INTERFACE *This,
#  define THIS                     INTERFACE *This
#  define DECLARE_INTERFACE(i)     typedef struct i { const struct i##Vtbl *lpVtbl; } i; \
                                   typedef struct i##Vtbl i##Vtbl; struct i##Vtbl
#  define DECLARE_INTERFACE_(i,b)  DECLARE_INTERFACE(i)
# endif

 
typedef unsigned long long ULONGLONG;
typedef long long          LONGLONG;
typedef unsigned short     WORD;
typedef short              SHORT;
typedef unsigned short     USHORT;
typedef void              *HMONITOR;
typedef void              *HDC;
typedef struct _RGNDATA    RGNDATA;
typedef struct tagPALETTEENTRY { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;

# ifndef _LARGE_INTEGER_DEFINED
#  define _LARGE_INTEGER_DEFINED
typedef union _LARGE_INTEGER { struct { DWORD LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
# endif

# ifndef _POINT_DEFINED
#  define _POINT_DEFINED
typedef struct tagPOINT { LONG x, y; } POINT;
typedef struct tagSIZE  { LONG cx, cy; } SIZE;
# endif

# include "vkd3d_d3d9_body.h"

#endif /* _WIN32 */
#endif /* VKD3D_D3D9_H */
