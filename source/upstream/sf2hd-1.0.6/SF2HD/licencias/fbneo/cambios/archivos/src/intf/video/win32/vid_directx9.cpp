// DirectX9 Enhanced video output
#include "burner.h"
#include <locale.h>
#include "vid_softfx.h"
#include "vid_overlay.h"
#include "vid_effect.h"

//#ifdef _MSC_VER
#pragma comment(lib, "d3d9")
#pragma comment(lib, "d3dx9")

//#define PRINT_DEBUG_INFO
//#define ENABLE_PROFILING FBNEO_DEBUG
//#define LOAD_EFFECT_FROM_FILE

#include <InitGuid.h>
#define DIRECT3D_VERSION 0x0900							// Use this Direct3D version
#define D3D_OVERLOADS
#include <d3d9.h>
#include <d3dx9effect.h>

const float PI = 3.14159265358979323846f;

typedef struct _D3DLVERTEX2 {
	union { FLOAT x;  FLOAT dvX; };
	union { FLOAT y;  FLOAT dvY; };
	union { FLOAT z;  FLOAT dvZ; };
	union { D3DCOLOR color; D3DCOLOR dcColor; };
	union { D3DCOLOR specular; D3DCOLOR dcSpecular; };
	union { FLOAT tu;  FLOAT dvTU; };
	union { FLOAT tv;  FLOAT dvTV; };
	union { FLOAT tu1; FLOAT dvTU1; };
	union { FLOAT tv1; FLOAT dvTV1; };
#if(DIRECT3D_VERSION >= 0x0500)
#if (defined __cplusplus) && (defined D3D_OVERLOADS)
	_D3DLVERTEX2() { }
	_D3DLVERTEX2(FLOAT _x, FLOAT _y, FLOAT _z, D3DCOLOR _color, D3DCOLOR _specular, FLOAT _tu, FLOAT _tv, FLOAT _tu1, FLOAT _tv1)
	{
		x = _x; y = _y; z = _z;
		color = _color; specular = _specular;
		tu = _tu; tv = _tv;
		tu1 = _tu1; tv1 = _tv1;
	}
#endif
#endif
} D3DLVERTEX2, *LPD3DLVERTEX2;

#define D3DFVF_LVERTEX2 ( D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2 | D3DFVF_TEXCOORDSIZE2(0) | D3DFVF_TEXCOORDSIZE2(1) | D3DFVF_TEXCOORDSIZE2(2) | D3DFVF_TEXCOORDSIZE2(3) )

#define RENDER_STRIPS (4)

#define DX9_SHADERPRECISION  ((nVidBlitterOpt[nVidSelect] & (7 << 28)) >> 28)
#define DX9_FILTER           ((nVidBlitterOpt[nVidSelect] & (3 << 24)) >> 24)
#define DX9_USE_PS20		 ( nVidBlitterOpt[nVidSelect] & (1 <<  9))
#define DX9_USE_FPTEXTURE    ( nVidBlitterOpt[nVidSelect] & (1 <<  8))

static IDirect3D9Ex* pD3D = NULL;							// Direct3D interface
static D3DPRESENT_PARAMETERS d3dpp;
static IDirect3DDevice9Ex* pD3DDevice = NULL;
static IDirect3DVertexBuffer9* pVB[RENDER_STRIPS] = { NULL, };
static IDirect3DTexture9* pTexture = NULL;
static IDirect3DTexture9* pScanlineTexture[2] = { NULL, };
static int nTextureWidth = 0, nTextureHeight = 0;
static IDirect3DSurface9* pSurface = NULL;

static IDirect3DVertexBuffer9* pIntermediateVB = NULL;
static IDirect3DTexture9* pIntermediateTexture = NULL;
static int nIntermediateTextureWidth, nIntermediateTextureHeight;

static ID3DXEffect* pEffect = NULL;
static ID3DXTextureShader* pEffectShader = NULL;
static D3DXHANDLE hTechnique = NULL;
//static D3DXHANDLE hScanIntensity = NULL;
static IDirect3DTexture9* pEffectTexture = NULL;
static VidEffect* pVidEffect = NULL;
static int nDX9HardFX = -1;

static double dPrevCubicB, dPrevCubicC;

static bool bUsePS14;

static int nGameWidth = 0, nGameHeight = 0;				// Game screen size
static int nGameImageWidth, nGameImageHeight;

static int nRotateGame;
static int nImageWidth, nImageHeight/*, nImageZoom*/;

static RECT Dest;

static unsigned int nD3DAdapter;

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <thread>

bool LoadD3DTextureFromFile(IDirect3DDevice9* device, const char* filename, IDirect3DTexture9*& texture, int& width, int& height)
{
	bool res = false;
	int comp;

	if (unsigned char* image = stbi_load(filename, &width, &height, &comp, 4))
	{
		device->CreateTexture(width, height, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, 0);
		if (texture)
		{
			D3DLOCKED_RECT rect;
			texture->LockRect(0, &rect, 0, D3DLOCK_DISCARD);
			unsigned char* dst = static_cast<unsigned char*>(rect.pBits);
			unsigned char* src = image;
			for (int i = 0; i < height; i++)
			{
				for (int j = 0; j < width; j++)
				{
					*dst++ = src[2];
					*dst++ = src[1];
					*dst++ = src[0];
					*dst++ = src[3];
					src+= 4;
				}
				dst+= (rect.Pitch)-width*4;
			}
			texture->UnlockRect(0);
			res = true;
		}
		stbi_image_free(image);
	}
	return res;
}

// ----------------------------------------------------------------------------
#ifdef PRINT_DEBUG_INFO
static TCHAR* TextureFormatString(D3DFORMAT nFormat)
{
	switch (nFormat) {
		case D3DFMT_X1R5G5B5:
			return _T("16-bit xRGB 1555");
		case D3DFMT_R5G6B5:
			return _T("16-bit RGB 565");
		case D3DFMT_X8R8G8B8:
			return _T("32-bit xRGB 8888");
		case D3DFMT_A8R8G8B8:
			return _T("32-bit ARGB 8888");
		case D3DFMT_A16B16G16R16F:
			return _T("64-bit ARGB 16161616fp");
		case D3DFMT_A32B32G32R32F:
			return _T("128-bit ARGB 32323232fp");
		default:
			return _T("unknown format");
	}

	return _T("unknown format");
}
#endif
// ----------------------------------------------------------------------------

static int GetTextureSize(int nSize)
{
	int nTextureSize = 128;

	while (nTextureSize < nSize) {
		nTextureSize <<= 1;
	}

	return nTextureSize;
}

/*
static void PutPixel(unsigned char** ppSurface, unsigned int nColour)
{
	switch (nVidScrnDepth) {
		case 15:
			*((unsigned short*)(*ppSurface)) = ((nColour >> 9) & 0x7C00) | ((nColour >> 6) & 0x03E0) | ((nColour >> 3) & 0x001F);
			*ppSurface += 2;
			break;
		case 16:
			*((unsigned short*)(*ppSurface)) = ((nColour >> 8) & 0xF800) | ((nColour >> 5) & 0x07E0) | ((nColour >> 3) & 0x001F);
			*ppSurface += 2;
			break;
		case 24:
			(*ppSurface)[0] = (nColour >> 16) & 0xFF;
			(*ppSurface)[1] = (nColour >>  8) & 0xFF;
			(*ppSurface)[2] = (nColour >>  0) & 0xFF;
			*ppSurface += 3;
			break;
		case 32:
			*((unsigned int*)(*ppSurface)) = nColour;
			*ppSurface += 4;
			break;
	}
}
*/

static UINT dx9GetAdapter(wchar_t* name)
{
	for (int a = pD3D->GetAdapterCount() - 1; a >= 0; a--)
	{
		D3DADAPTER_IDENTIFIER9 identifier;

		pD3D->GetAdapterIdentifier(a, 0, &identifier);
		if (identifier.DeviceName[11] == name[11]) {
			return a;
		}
	}

	return 0;
}

// Select optimal full-screen resolution
int dx9SelectFullscreenMode(VidSDisplayScoreInfo* pScoreInfo)
{
	//int nWidth, nHeight;

	if (bVidArcaderes) {
		if (!VidSGetArcaderes((int*)&(pScoreInfo->nBestWidth), (int*)&(pScoreInfo->nBestHeight))) {
			return 1;
		}
	} else {
		if (nScreenSize) {
			D3DFORMAT nFormat = (nVidDepth == 16) ? D3DFMT_R5G6B5 : D3DFMT_X8R8G8B8;
			D3DDISPLAYMODE dm;

			memset(pScoreInfo, 0, sizeof(VidSDisplayScoreInfo));
			pScoreInfo->nRequestedZoom = nScreenSize;
			VidSInitScoreInfo(pScoreInfo);

			// Enumerate the available screenmodes
			for (int i = pD3D->GetAdapterModeCount(nD3DAdapter, nFormat) - 1; i >= 0; i--) {
				if (FAILED(pD3D->EnumAdapterModes(nD3DAdapter, nFormat, i, &dm))) {
					return 1;
				}
				pScoreInfo->nModeWidth = dm.Width;
				pScoreInfo->nModeHeight = dm.Height;

				VidSScoreDisplayMode(pScoreInfo);
			}

			if (pScoreInfo->nBestWidth == -1U) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_UI_FULL_NOMODE));
				FBAPopupDisplay(PUF_TYPE_ERROR);
				return 1;
			}
		} else {
			pScoreInfo->nBestWidth = nVidWidth;
			pScoreInfo->nBestHeight = nVidHeight;
		}
	}

	if (!bDrvOkay && (pScoreInfo->nBestWidth < 640 || pScoreInfo->nBestHeight < 480)) {
		return 1;
	}

	return 0;
}

// ----------------------------------------------------------------------------

static void FillEffectTexture()
{
	FLOAT B = (FLOAT)dVidCubicB;
	FLOAT C = (FLOAT)dVidCubicC;

	if (pEffect == NULL) {
		return;
	}

/*
	if (dVidCubicSharpness > 0.5) {
		C = dVidCubicSharpness;
		B = 0.0;
	} else {
		C = dVidCubicSharpness;
		B = 1.0 - 2.0 * C;
	}
*/

	if (DX9_SHADERPRECISION == 4 || bUsePS14) {
		B = 0.0;
	}

	if (pEffectShader && pEffectTexture) {
		pEffectShader->SetFloat("B", B);
		pEffectShader->SetFloat("C", C);

		D3DXFillTextureTX(pEffectTexture, pEffectShader);
	}

	pEffect->SetFloat("B", B);
	pEffect->SetFloat("C", C);
}

// ----------------------------------------------------------------------------

static void dx9ReleaseResources()
{
	RELEASE(pEffect);
	RELEASE(pEffectShader);
	RELEASE(pEffectTexture);

	RELEASE(pScanlineTexture[0]);
	RELEASE(pScanlineTexture[1]);
	RELEASE(pIntermediateTexture);

	RELEASE(pSurface);
	RELEASE(pTexture);

	for (int y = 0; y < RENDER_STRIPS; y++) {
		RELEASE(pVB[y]);
	}
	RELEASE(pIntermediateVB);
}

static int dx9Exit()
{
	dx9ReleaseResources();

	VidOverlayEnd();
	VidSFreeVidImage();

	RELEASE(pD3DDevice);
	RELEASE(pD3D);

	nRotateGame = 0;

	return 0;
}

static int dx9SurfaceInit()
{
	D3DFORMAT nFormat = D3DFMT_UNKNOWN;

	if (nRotateGame & 1) {
		nVidImageWidth = nGameHeight;
		nVidImageHeight = nGameWidth;
	} else {
		nVidImageWidth = nGameWidth;
		nVidImageHeight = nGameHeight;
	}

	nGameImageWidth = nVidImageWidth;
	nGameImageHeight = nVidImageHeight;

	if (bDrvOkay && (BurnDrvGetFlags() & BDF_16BIT_ONLY)) {
		nVidImageDepth = 15;
	} else {
		nVidImageDepth = nVidScrnDepth;
	}

	// wtf
	nVidImageDepth = nVidScrnDepth;

	switch (nVidImageDepth) {
		case 32:
			nFormat = D3DFMT_X8R8G8B8;
			break;
		case 24:
			nFormat = D3DFMT_R8G8B8;
			break;
		case 16:
			nFormat = D3DFMT_R5G6B5;
			break;
		case 15:
			nFormat = D3DFMT_X1R5G5B5;
			break;
	}

	nVidImageBPP = (nVidImageDepth + 7) >> 3;
	nBurnBpp = nVidImageBPP;					// Set Burn library Bytes per pixel

	// Use our callback to get colors:
	SetBurnHighCol(nVidImageDepth);

	// Make the normal memory buffer
	if (VidSAllocVidImage()) {
		dx9Exit();
		return 1;
	}

	if (FAILED(pD3DDevice->CreateOffscreenPlainSurface(nVidImageWidth, nVidImageHeight, nFormat, D3DPOOL_DEFAULT, &pSurface, NULL))) {
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Error: Couldn't create surface.\n"));
#endif
		return 1;
	}
#ifdef PRINT_DEBUG_INFO
	dprintf(_T("  * Allocated a %i x %i (%s) surface.\n"), nVidImageWidth, nVidImageHeight, TextureFormatString(nFormat));
#endif

	nTextureWidth = GetTextureSize(nGameImageWidth);
	nTextureHeight = GetTextureSize(nGameImageHeight);

	if (FAILED(pD3DDevice->CreateTexture(nTextureWidth, nTextureHeight, 1, D3DUSAGE_RENDERTARGET, nFormat, D3DPOOL_DEFAULT, &pTexture, NULL))) {
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Error: Couldn't create texture.\n"));
#endif
		return 1;
	}
#ifdef PRINT_DEBUG_INFO
	dprintf(_T("  * Allocated a %i x %i (%s) image texture.\n"), nTextureWidth, nTextureHeight, TextureFormatString(nFormat));
#endif

	return 0;
}

static int dx9EffectSurfaceInit()
{
	D3DFORMAT nFormat;

	if (DX9_FILTER == 2 && (bUsePS14 || (DX9_SHADERPRECISION != 0 && DX9_SHADERPRECISION != 2))) {
		switch (DX9_SHADERPRECISION) {
			case 0:
				nFormat = D3DFMT_A32B32G32R32F;
				break;
			case 1:
				nFormat = D3DFMT_A16B16G16R16F;
				break;
			case 2:
				nFormat = D3DFMT_A32B32G32R32F;
				break;
			case 3:
				nFormat = D3DFMT_A16B16G16R16F;
				break;
			default:
				nFormat = D3DFMT_A8R8G8B8;
		}

		if (bUsePS14) {
			nFormat = D3DFMT_A8R8G8B8;
		}

		if (FAILED(pD3DDevice->CreateTexture(1024, 1, 1, D3DUSAGE_RENDERTARGET, nFormat, D3DPOOL_DEFAULT, &pEffectTexture, NULL))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't create effects texture.\n"));
#endif
			return 1;
		}
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Allocated a %i x %i (%s) LUT texture.\n"), 1024, 1, TextureFormatString(nFormat));
#endif
	}

	if ((DX9_FILTER == 2 && (bUsePS14 || DX9_SHADERPRECISION >= 2))) {
		if (nVidFullscreen) {
			nIntermediateTextureWidth = GetTextureSize(nRotateGame ? nVidScrnHeight : nVidScrnWidth);
		}
		else {
			nIntermediateTextureWidth = GetTextureSize(nRotateGame ? SystemWorkArea.bottom - SystemWorkArea.top : SystemWorkArea.right - SystemWorkArea.left);
		}
		nIntermediateTextureHeight = nTextureHeight;

		nFormat = D3DFMT_A8R8G8B8;
		if ((DX9_FILTER == 2) && !bUsePS14 && DX9_USE_FPTEXTURE) {
#if 0
			if ((DX9_SHADERPRECISION == 0 || DX9_SHADERPRECISION == 2)) {
				nFormat = D3DFMT_A32B32G32R32F;
			}
			else {
				nFormat = D3DFMT_A16B16G16R16F;
			}
#else
			nFormat = D3DFMT_A16B16G16R16F;
#endif
		}

		if (FAILED(pD3DDevice->CreateTexture(nIntermediateTextureWidth, nIntermediateTextureHeight, 1, D3DUSAGE_RENDERTARGET, nFormat, D3DPOOL_DEFAULT, &pIntermediateTexture, NULL))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't create intermediate texture.\n"));
#endif
			return 1;
		}
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Allocated a %i x %i (%s) intermediate texture.\n"), nIntermediateTextureWidth, nIntermediateTextureHeight, TextureFormatString(nFormat));
#endif
	}

	{
		// Clear textures and set border colour

		IDirect3DSurface9* pSurf;

		pTexture->GetSurfaceLevel(0, &pSurf);
		pD3DDevice->ColorFill(pSurf, 0, D3DCOLOR_XRGB(0, 0, 0));
		RELEASE(pSurf);

		if (pIntermediateTexture) {
			pIntermediateTexture->GetSurfaceLevel(0, &pSurf);
			pD3DDevice->ColorFill(pSurf, 0, D3DCOLOR_XRGB(0, 0, 0));
			RELEASE(pSurf);
		}

		pD3DDevice->SetSamplerState(0, D3DSAMP_BORDERCOLOR, D3DCOLOR_XRGB(0, 0, 0));
		pD3DDevice->SetSamplerState(1, D3DSAMP_BORDERCOLOR, D3DCOLOR_XRGB(0, 0, 0));
	}

	// Allocate scanline textures
	for (int i = 0, nSize = 2; i < 2; i++, nSize <<= 1) {
		RECT rect = { 0, 0, nSize, nSize };
		IDirect3DSurface9* pSurf = NULL;

		unsigned int scan2x2[] = { 0xFFFFFF, 0xFFFFFF,
									0x000000, 0x000000 };

		unsigned int scan4x4[] = { 0x9F9F9F, 0x9F9F9F, 0x9F9F9F, 0x9F9F9F,
									0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF,
									0x9F9F9F, 0x9F9F9F, 0x9F9F9F, 0x9F9F9F,
									0x000000, 0x000000, 0x000000, 0x000000 };

		unsigned int* scandata[] = { scan2x2, scan4x4 };

		if (FAILED(pD3DDevice->CreateTexture(nSize, nSize, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &(pScanlineTexture[i]), NULL))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't create texture.\n"));
#endif
			return 1;
		}
		if (FAILED(pScanlineTexture[i]->GetSurfaceLevel(0, &pSurf))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't get texture surface.\n"));
#endif
		}

		if (FAILED(D3DXLoadSurfaceFromMemory(pSurf, NULL, &rect, scandata[i], D3DFMT_X8R8G8B8, nSize * sizeof(int), NULL, &rect, D3DX_FILTER_NONE, 0))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: D3DXLoadSurfaceFromMemory failed.\n"));
#endif
		}

		RELEASE(pSurf);
	}

	return 0;
}

int dx9GeometryInit()
{
	for (int y = 0; y < RENDER_STRIPS; y++) {

		D3DLVERTEX2 vScreen[4];

		// The polygons for the emulator image on the screen
		{
			int nWidth = pIntermediateTexture ? nImageWidth : nGameImageWidth;
			int nHeight = nGameImageHeight;
			int nTexWidth = pIntermediateTexture ? nIntermediateTextureWidth : nTextureWidth;
			int nTexHeight = nTextureHeight;

			// Add 0.0000001 to ensure consistent rounding
			double dTexCoordXl = 0.0000001;
			double dTexCoordXr = (double)nWidth / (double)nTexWidth + 0.0000001;
			double dTexCoordYt = (double)nHeight * (double)(y + 0) / (double)(nTexHeight * RENDER_STRIPS) + 0.0000001;
			double dTexCoordYb = (double)nHeight * (double)(y + 1) / (double)(nTexHeight * RENDER_STRIPS) + 0.0000001;

			double dLeft = 1.0 - 2.0;
			double dRight = 1.0 - 0.0;
			double dTop = 1.0 - (((double)((nRotateGame & 1) ? (RENDER_STRIPS - y - 0) : (y + 0))) * 2.0 / RENDER_STRIPS);
			double dBottom = 1.0 - (((double)((nRotateGame & 1) ? (RENDER_STRIPS - y - 1) : (y + 1))) * 2.0 / RENDER_STRIPS);

			// ugly fix for flipped game, modified by regret
			if ((nRotateGame & 1) && (nRotateGame & 2)) {
				dTop = 1.0 - (((double)(y + 0)) * 2.0 / RENDER_STRIPS);
				dBottom = 1.0 - (((double)(y + 1)) * 2.0 / RENDER_STRIPS);
			}
			else if (nRotateGame & 2) {
				dTop = 1.0 - (((double)(RENDER_STRIPS - y - 0)) * 2.0 / RENDER_STRIPS);
				dBottom = 1.0 - (((double)(RENDER_STRIPS - y - 1)) * 2.0 / RENDER_STRIPS);
			}

			if (pIntermediateTexture) {
				dTexCoordXl += 0.5 / (double)nIntermediateTextureWidth;
				dTexCoordXr += 0.5 / (double)nIntermediateTextureWidth;
				dTexCoordYt += 1.0 / (double)nIntermediateTextureHeight;
				dTexCoordYb += 1.0 / (double)nIntermediateTextureHeight;
			}

#if 0
			if (nPreScaleEffect) {
				if (nPreScale & 1) {
					nWidth *= nPreScaleZoom;
					nTexWidth = nPreScaleTextureWidth;
				}
				if (nPreScale & 2) {
					nHeight *= nPreScaleZoom;
					nTexHeight = nPreScaleTextureHeight;
				}
			}
#endif

			// Set up the vertices for the game image, including the texture coordinates for the game image only
			// ugly fix for flipped game, modified by regret
			if (nRotateGame & 1) {
				vScreen[(nRotateGame & 2) ? 3 : 0] = D3DLVERTEX2(dTop, dLeft, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXr : dTexCoordXl, dTexCoordYt, 0, 0);
				vScreen[(nRotateGame & 2) ? 2 : 1] = D3DLVERTEX2(dTop, dRight, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXl : dTexCoordXr, dTexCoordYt, 0, 0);
				vScreen[(nRotateGame & 2) ? 1 : 2] = D3DLVERTEX2(dBottom, dLeft, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXr : dTexCoordXl, dTexCoordYb, 0, 0);
				vScreen[(nRotateGame & 2) ? 0 : 3] = D3DLVERTEX2(dBottom, dRight, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXl : dTexCoordXr, dTexCoordYb, 0, 0);
			}
			else {
				vScreen[(nRotateGame & 2) ? 3 : 0] = D3DLVERTEX2(dLeft, dTop, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXr : dTexCoordXl, dTexCoordYt, 0, 0);
				vScreen[(nRotateGame & 2) ? 2 : 1] = D3DLVERTEX2(dRight, dTop, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXl : dTexCoordXr, dTexCoordYt, 0, 0);
				vScreen[(nRotateGame & 2) ? 1 : 2] = D3DLVERTEX2(dLeft, dBottom, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXr : dTexCoordXl, dTexCoordYb, 0, 0);
				vScreen[(nRotateGame & 2) ? 0 : 3] = D3DLVERTEX2(dRight, dBottom, 0.0, 0xFFFFFFFF, 0, (nRotateGame & 2) ? dTexCoordXl : dTexCoordXr, dTexCoordYb, 0, 0);
			}

			{
				// Set up the 2nd pair of texture coordinates, used for scanlines or the high performance version of the cubic filter
				double dScanOffset = nGameImageHeight / -2.0;

				dScanOffset += 0.5;

				// Set the texture coordinates for the scanlines
				if (nRotateGame & 1) {
					vScreen[nRotateGame & 2 ? 3 : 0].tu1 = dScanOffset + 0.0;					vScreen[nRotateGame & 2 ? 3 : 0].tv1 = dScanOffset + 0.0 + 0.0000001;
					vScreen[nRotateGame & 2 ? 2 : 1].tu1 = dScanOffset + (double)nGameHeight;	vScreen[nRotateGame & 2 ? 2 : 1].tv1 = dScanOffset + 0.0 + 0.0000001;
					vScreen[nRotateGame & 2 ? 1 : 2].tu1 = dScanOffset + 0.0;					vScreen[nRotateGame & 2 ? 1 : 2].tv1 = dScanOffset + (double)nGameWidth / RENDER_STRIPS + 0.0000001;
					vScreen[nRotateGame & 2 ? 0 : 3].tu1 = dScanOffset + (double)nGameHeight;	vScreen[nRotateGame & 2 ? 0 : 3].tv1 = dScanOffset + (double)nGameWidth / RENDER_STRIPS + 0.0000001;
				}
				else {
					vScreen[nRotateGame & 2 ? 3 : 0].tu1 = dScanOffset + 0.0;					vScreen[nRotateGame & 2 ? 3 : 0].tv1 = dScanOffset + 0.0 + 0.0000001;
					vScreen[nRotateGame & 2 ? 2 : 1].tu1 = dScanOffset + (double)nGameWidth;	vScreen[nRotateGame & 2 ? 2 : 1].tv1 = dScanOffset + 0.0 + 0.0000001;
					vScreen[nRotateGame & 2 ? 1 : 2].tu1 = dScanOffset + 0.0;					vScreen[nRotateGame & 2 ? 1 : 2].tv1 = dScanOffset + (double)nGameHeight / RENDER_STRIPS + 0.0000001;
					vScreen[nRotateGame & 2 ? 0 : 3].tu1 = dScanOffset + (double)nGameWidth;	vScreen[nRotateGame & 2 ? 0 : 3].tv1 = dScanOffset + (double)nGameHeight / RENDER_STRIPS + 0.0000001;
				}
			}
		}

		{
			D3DLVERTEX2* pVertexData;

			if (FAILED(pVB[y]->Lock(0, 4 * sizeof(D3DLVERTEX2), (void**)&pVertexData, 0))) {
#ifdef PRINT_DEBUG_INFO
				dprintf(_T("  * Error: Couldn't create vertex buffer.\n"));
#endif
				return 1;
			}
			memcpy(pVertexData, &vScreen, 4 * sizeof(D3DLVERTEX2));
			pVB[y]->Unlock();
		}
	}

	if (pIntermediateTexture) {
		D3DLVERTEX2* pVertexData;
		D3DLVERTEX2 vTemp[4];

		double dTexCoordXl = 0.0;
		double dTexCoordXr = (double)nGameImageWidth / (double)nTextureWidth;
		double dTexCoordYt = 0.0 + 0.0000001;
		double dTexCoordYb = 1.0 + 0.0000001;

		if (DX9_FILTER == 1) {
			dTexCoordYt -= 0.5 / nTextureHeight;
			dTexCoordYb -= 0.5 / nTextureHeight;
		}

		vTemp[0] = D3DLVERTEX2(-1.0, 1.0, 0.0, 0xFFFFFFFF, 0, dTexCoordXl, dTexCoordYt, 0.5, 0.5);
		vTemp[1] = D3DLVERTEX2(1.0, 1.0, 0.0, 0xFFFFFFFF, 0, dTexCoordXr, dTexCoordYt, 0.5 + nGameImageWidth, 0.5);
		vTemp[2] = D3DLVERTEX2(-1.0, -1.0, 0.0, 0xFFFFFFFF, 0, dTexCoordXl, dTexCoordYb, 0.5, 0.5 + nGameImageHeight);
		vTemp[3] = D3DLVERTEX2(1.0, -1.0, 0.0, 0xFFFFFFFF, 0, dTexCoordXr, dTexCoordYb, 0.5 + nGameImageWidth, 0.5 + nGameImageHeight);

		if (FAILED(pIntermediateVB->Lock(0, 4 * sizeof(D3DLVERTEX2), (void**)&pVertexData, 0))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't create vertex buffer.\n"));
#endif
			return 1;
		}

		memcpy(pVertexData, &vTemp, 4 * sizeof(D3DLVERTEX2));
		pIntermediateVB->Unlock();
	}

	return 0;
}

int dx9EffectInit()
{
	//	Set up the bicubic filter

	//	char szB[MAX_PATH] = "(1.0)";
	//	char szC[MAX_PATH] = "(0.0)";
	//	D3DXMACRO d3dxm[] = {{ "USE_BC_MACRO", "1", }, { "B", szB, }, { "C", szC, }, { NULL, NULL, }};

	char* pszTechniqueOpt[] = { "ScanBilinear", "Bilinear", "ScanPoint", "Point" };
	char* pszTechnique = NULL;

	ID3DXBuffer* pErrorBuffer = NULL;
	FLOAT pFloatArray[2];

	pEffect = NULL;
	pEffectShader = NULL;

	D3DXCreateBuffer(0x10000, &pErrorBuffer);

#ifdef LOAD_EFFECT_FROM_FILE
	if (FAILED(D3DXCreateEffectFromFile(pD3DDevice, _T("bicubic.fx"), NULL /* d3dxm */, NULL, D3DXSHADER_ENABLE_BACKWARDS_COMPATIBILITY, NULL, &pEffect, &pErrorBuffer))) {
#else
	if (FAILED(D3DXCreateEffectFromResource(pD3DDevice, NULL, MAKEINTRESOURCE(ID_DX9EFFECT), NULL /* d3dxm */, NULL, D3DXSHADER_ENABLE_BACKWARDS_COMPATIBILITY, NULL, &pEffect, &pErrorBuffer))) {
#endif
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Error: Couldn't compile effect.\n"));
		dprintf(_T("\n%hs\n\n"), pErrorBuffer->GetBufferPointer());
#endif
		goto HANDLE_ERROR;
	}

	// Check if we need to use PS1.4 (instead of 2.0)
	bUsePS14 = !DX9_USE_PS20;
	if (pEffect->GetTechniqueByName("SinglePassHQBicubic") == NULL) {
		bUsePS14 = true;
	}

	if (dx9EffectSurfaceInit()) {
		goto HANDLE_ERROR;
	}

	switch (DX9_FILTER) {
	case 1: {
		pszTechnique = pszTechniqueOpt[0];
		break;
	}
	case 2: {
		char* pszFunction[8] = { "SinglePassHQBicubic", "SinglePassBicubic", "MultiPassHQBicubic", "MultiPassBicubic", "MultiPassHP20Bicubic", "MultiPassHP14Bicubic", "MultiPassHP14Bicubic", "MultiPassHP14Bicubic" };
		pszTechnique = pszFunction[bUsePS14 ? 7 : DX9_SHADERPRECISION];
		break;
	}
	default: {
		pszTechnique = pszTechniqueOpt[3];
		break;
	}
	}

	pEffect->SetTexture("imageTexture", pTexture);
	pEffect->SetTexture("intermediateTexture", pIntermediateTexture);
	pEffect->SetTexture("scanTexture", pScanlineTexture[(nImageHeight / nGameImageHeight >= 4) ? 1 : 0]);

	pFloatArray[0] = nTextureWidth; pFloatArray[1] = nTextureHeight;
	pEffect->SetFloatArray("imageSize", pFloatArray, 2);
	pFloatArray[0] = 1.0 / nTextureWidth; pFloatArray[1] = 1.0 / nTextureHeight;
	pEffect->SetFloatArray("texelSize", pFloatArray, 2);

	/*
		{
			FLOAT fScanIntensity[4] = { (float)((nVidScanIntensity >> 16) & 255) / 255.0,
										(float)((nVidScanIntensity >>  8) & 255) / 255.0,
										(float)((nVidScanIntensity >>  0) & 255) / 255.0,
										(float)((nVidScanIntensity >> 24) & 255) / 255.0 };

			pEffect->SetFloatArray("scanIntensity", fScanIntensity, 4);
		}
	*/
	hTechnique = pEffect->GetTechniqueByName(pszTechnique);
	if (FAILED(pEffect->SetTechnique(hTechnique))) {
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Error: Couldn't set technique.\n"));
#endif
		goto HANDLE_ERROR;
	}

	pEffect->SetTexture("weightTex", pEffectTexture);

	{
		ID3DXBuffer* pEffectShaderBuffer = NULL;
		D3DXCreateBuffer(0x10000, &pEffectShaderBuffer);

#ifdef LOAD_EFFECT_FROM_FILE
		if (FAILED(D3DXCompileShaderFromFile(_T("bicubic.fx"), NULL, NULL, (DX9_SHADERPRECISION < 4 && !bUsePS14) ? "genWeightTex20" : "genWeightTex14", "tx_1_0", 0, &pEffectShaderBuffer, &pErrorBuffer, NULL))) {
#else
		if (FAILED(D3DXCompileShaderFromResource(NULL, MAKEINTRESOURCE(ID_DX9EFFECT), NULL, NULL, (DX9_SHADERPRECISION < 4 && !bUsePS14) ? "genWeightTex20" : "genWeightTex14", "tx_1_0", 0, &pEffectShaderBuffer, &pErrorBuffer, NULL))) {
#endif
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't compile shader.\n"));
			dprintf(_T("\n%hs\n\n"), pErrorBuffer->GetBufferPointer());
#endif
			goto HANDLE_ERROR;
		}

		if (FAILED(D3DXCreateTextureShader((DWORD*)(pEffectShaderBuffer->GetBufferPointer()), &pEffectShader))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't create texture shader.\n"));
#endif
			RELEASE(pEffectShaderBuffer);

			goto HANDLE_ERROR;
		}

		FillEffectTexture();

		RELEASE(pEffectShaderBuffer);
	}

	RELEASE(pErrorBuffer);

	return 0;

HANDLE_ERROR:

	RELEASE(pErrorBuffer);

	return 1;
}

static void dx9DrawOSD()
{
	extern bool bEditActive;
	if (bEditActive) {
		VidOverlaySetChatInput(EditText);
	}

	VidOverlayRender(Dest, nGameWidth, nGameHeight, 0); // bVidDX9Scanlines ? (nVidScanIntensity & 0xFF) : 0.f);
}

static int dx9Init()
{
	if (nVidFullscreen && !hScrnWnd) {
		return 1;
	}

#ifdef ENABLE_PROFILING
	ProfileInit();
#endif

#ifdef PRINT_DEBUG_INFO
	dprintf(_T("*** Initialising Direct3D 9 blitter.\n"));
#endif

	hVidWnd = hScrnWnd;								// Use Screen window for video

	// Get pointer to Direct3D
	if (bVidDX9LegacyRenderer) {
		pD3D = (IDirect3D9Ex *)Direct3DCreate9(D3D_SDK_VERSION);
	}
	else {
		Direct3DCreate9Ex(D3D_SDK_VERSION, &pD3D);
	}
	if (pD3D == NULL) {
#ifdef PRINT_DEBUG_INFO
		dprintf(_T("  * Error: Couldn't initialise Direct3D.\n"));
#endif
		dx9Exit();
		return 1;
	}

	nRotateGame = 0;
	if (bDrvOkay) {
		if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
			if (nVidRotationAdjust & 1) {
				nRotateGame |= (nVidRotationAdjust & 2);
			}
			else {
				nRotateGame |= 1;
			}
		}

		if (BurnDrvGetFlags() & BDF_ORIENTATION_FLIPPED) {
			nRotateGame ^= 2;
		}
	}

	nD3DAdapter = D3DADAPTER_DEFAULT;
	if (nRotateGame & 1 && VerScreen[0]) {
		nD3DAdapter = dx9GetAdapter(VerScreen);
	}
	else {
		if (HorScreen[0]) {
			nD3DAdapter = dx9GetAdapter(HorScreen);
		}
	}

	// check selected adapter
	D3DDISPLAYMODE dm;
	pD3D->GetAdapterDisplayMode(nD3DAdapter, &dm);

	memset(&d3dpp, 0, sizeof(d3dpp));
	if (nVidFullscreen) {
		VidSDisplayScoreInfo ScoreInfo;
		if (dx9SelectFullscreenMode(&ScoreInfo)) {
			dx9Exit();
			return 1;
		}
		d3dpp.BackBufferWidth = ScoreInfo.nBestWidth;
		d3dpp.BackBufferHeight = ScoreInfo.nBestHeight;
		d3dpp.BackBufferFormat = (nVidDepth == 16) ? D3DFMT_R5G6B5 : D3DFMT_X8R8G8B8;
		d3dpp.SwapEffect = D3DSWAPEFFECT_FLIP;
		d3dpp.BackBufferCount = bVidTripleBuffer ? 2 : 1;
		d3dpp.hDeviceWindow = hVidWnd;
		d3dpp.Windowed = bVidDX9WinFullscreen;
		d3dpp.FullScreen_RefreshRateInHz = D3DPRESENT_RATE_DEFAULT;
		d3dpp.PresentationInterval = bVidVSync ? D3DPRESENT_INTERVAL_DEFAULT : D3DPRESENT_INTERVAL_IMMEDIATE;
		if (bVidDX9WinFullscreen) {
			d3dpp.SwapEffect = bVidVSync || bVidDX9LegacyRenderer ? D3DSWAPEFFECT_COPY : D3DSWAPEFFECT_FLIPEX;
			MoveWindow(hScrnWnd, 0, 0, d3dpp.BackBufferWidth, d3dpp.BackBufferHeight, TRUE);
		}
	} else {
		RECT rect;
		GetClientRect(hVidWnd, &rect);
		d3dpp.BackBufferWidth = rect.right - rect.left;
		d3dpp.BackBufferHeight = rect.bottom - rect.top;
		d3dpp.BackBufferFormat = D3DFMT_UNKNOWN;
		d3dpp.SwapEffect = bVidVSync || bVidDX9LegacyRenderer ? D3DSWAPEFFECT_COPY : D3DSWAPEFFECT_FLIPEX;
		d3dpp.BackBufferCount = 1;
		d3dpp.hDeviceWindow = hVidWnd;
		d3dpp.Windowed = TRUE;
		d3dpp.PresentationInterval = bVidVSync ? D3DPRESENT_INTERVAL_DEFAULT : D3DPRESENT_INTERVAL_IMMEDIATE;
	}

	D3DDISPLAYMODEEX dmex;
	dmex.Format = d3dpp.BackBufferFormat;
	dmex.Width = d3dpp.BackBufferWidth;
	dmex.Height = d3dpp.BackBufferHeight;
	dmex.RefreshRate = d3dpp.FullScreen_RefreshRateInHz;
	dmex.ScanLineOrdering = D3DSCANLINEORDERING_UNKNOWN;
	dmex.Size = sizeof(D3DDISPLAYMODEEX);

	DWORD dwBehaviorFlags = D3DCREATE_FPU_PRESERVE;
	dwBehaviorFlags |= bVidHardwareVertex ? D3DCREATE_HARDWARE_VERTEXPROCESSING : D3DCREATE_SOFTWARE_VERTEXPROCESSING;
#ifdef _DEBUG
	dwBehaviorFlags |= D3DCREATE_DISABLE_DRIVER_MANAGEMENT;
#endif

	HRESULT hRet;
	if (bVidDX9LegacyRenderer) {
		hRet = pD3D->CreateDevice(nD3DAdapter, D3DDEVTYPE_HAL, hVidWnd, dwBehaviorFlags, &d3dpp, (IDirect3DDevice9 **)&pD3DDevice);
	} else {
		hRet = pD3D->CreateDeviceEx(nD3DAdapter, D3DDEVTYPE_HAL, hVidWnd, dwBehaviorFlags, &d3dpp, d3dpp.Windowed ? NULL : &dmex, &pD3DDevice);
	}

	if (FAILED(hRet)) {
		if (nVidFullscreen) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_UI_FULL_PROBLEM), d3dpp.BackBufferWidth, d3dpp.BackBufferHeight, d3dpp.BackBufferFormat, d3dpp.FullScreen_RefreshRateInHz);
			if (bVidArcaderes && (d3dpp.BackBufferWidth != 320 && d3dpp.BackBufferHeight != 240)) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_UI_FULL_CUSTRES));
			}
			FBAPopupDisplay(PUF_TYPE_ERROR);
		}

		dx9Exit();
		return 1;
	}

	{
		D3DDISPLAYMODE dm;
		pD3D->GetAdapterDisplayMode(nD3DAdapter, &dm);
		nVidScrnWidth = dm.Width; nVidScrnHeight = dm.Height;
		nVidScrnDepth = (dm.Format == D3DFMT_R5G6B5) ? 16 : 32;
	}

	nGameWidth = nVidImageWidth; nGameHeight = nVidImageHeight;

	nRotateGame = 0;
	if (bDrvOkay) {
		// Get the game screen size
		BurnDrvGetVisibleSize(&nGameWidth, &nGameHeight);

		if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
			if (nVidRotationAdjust & 1) {
				int n = nGameWidth;
				nGameWidth = nGameHeight;
				nGameHeight = n;
				nRotateGame |= (nVidRotationAdjust & 2);
			}
			else {
				nRotateGame |= 1;
			}
		}

		if (BurnDrvGetFlags() & BDF_ORIENTATION_FLIPPED) {
			nRotateGame ^= 2;
		}
	}

	//	VidSSetupGamma(BlitFXPrim);

		// Initialize the buffer surfaces
	if (dx9SurfaceInit()) {
		dx9Exit();
		return 1;
	}
	if (dx9EffectInit()) {
		dx9Exit();
		return 1;
	}

	for (int y = 0; y < RENDER_STRIPS; y++) {
		if (FAILED(pD3DDevice->CreateVertexBuffer(4 * sizeof(D3DLVERTEX2), D3DUSAGE_WRITEONLY, D3DFVF_LVERTEX2, D3DPOOL_DEFAULT, &pVB[y], NULL))) {
			dx9Exit();
			return 1;
		}
	}
	if (FAILED(pD3DDevice->CreateVertexBuffer(4 * sizeof(D3DLVERTEX2), D3DUSAGE_WRITEONLY, D3DFVF_LVERTEX2, D3DPOOL_DEFAULT, &pIntermediateVB, NULL))) {
		dx9Exit();
		return 1;
	}

	nImageWidth = 0;
	nImageHeight = 0;

	dPrevCubicB = dPrevCubicC = -999;

	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE);
	pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);

	// Overlay
	VidOverlayInit(pD3DDevice);

#ifdef PRINT_DEBUG_INFO
	{
		dprintf(_T("  * Initialisation complete: %.2lfMB texture memory free (total).\n"), (double)pD3DDevice->GetAvailableTextureMem() / (1024 * 1024));
		dprintf(_T("    Displaying and rendering in %i-bit mode, emulation running in %i-bit mode.\n"), nVidScrnDepth, nVidImageDepth);
		if (nVidFullscreen) {
			dprintf(_T("    Running in fullscreen mode (%i x %i), "), nVidScrnWidth, nVidScrnHeight);
			dprintf(_T("using a %s buffer.\n"), bVidTripleBuffer ? _T("triple") : _T("double"));
		}
		else {
			dprintf(_T("    Running in windowed mode, using D3DSWAPEFFECT_COPY to present the image.\n"));
		}
	}
#endif

	return 0;
}

static int dx9Reset()
{
	dx9ReleaseResources();

	if (FAILED(pD3DDevice->Reset(&d3dpp))) {
		return 1;
	}

	dx9SurfaceInit();
	dx9EffectInit();

	for (int y = 0; y < RENDER_STRIPS; y++) {
		pD3DDevice->CreateVertexBuffer(4 * sizeof(D3DLVERTEX2), D3DUSAGE_WRITEONLY, D3DFVF_LVERTEX2, D3DPOOL_DEFAULT, &pVB[y], NULL);
	}
	pD3DDevice->CreateVertexBuffer(4 * sizeof(D3DLVERTEX2), D3DUSAGE_WRITEONLY, D3DFVF_LVERTEX2, D3DPOOL_DEFAULT, &pIntermediateVB, NULL);

	pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE);
	pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);

	nImageWidth = 0; nImageHeight = 0;

	dPrevCubicB = dPrevCubicC = -999;

	return 0;
}

static int dx9Scale(RECT* rect, int nWidth, int nHeight)
{
	return VidSScaleImage(rect, nWidth, nHeight, bVidScanRotate);
}

// Copy BlitFXsMem to pddsBlitFX
static int dx9Render()
{
	GetClientRect(hVidWnd, &Dest);

	pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, bVidDX9Bilinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
	pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, bVidDX9Bilinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);

	if (bVidArcaderes) {
		Dest.left = (Dest.right + Dest.left) / 2;
		Dest.left -= nGameWidth / 2;
		Dest.right = Dest.left + nGameWidth;

		Dest.top = (Dest.top + Dest.bottom) / 2;
		Dest.top -= nGameHeight / 2;
		Dest.bottom = Dest.top + nGameHeight;
	}
	else {
		dx9Scale(&Dest, nGameWidth, nGameHeight);
	}

	{
		int nNewImageWidth = nRotateGame ? (Dest.bottom - Dest.top) : (Dest.right - Dest.left);
		int nNewImageHeight = nRotateGame ? (Dest.right - Dest.left) : (Dest.bottom - Dest.top);

		if (nImageWidth != nNewImageWidth || nImageHeight != nNewImageHeight) {
			nImageWidth = nNewImageWidth;
			nImageHeight = nNewImageHeight;
			dx9GeometryInit();
		}
	}

	{
		if (dPrevCubicB != dVidCubicB || dPrevCubicC != dVidCubicC) {
			dPrevCubicB = dVidCubicB;
			dPrevCubicC = dVidCubicC;
			FillEffectTexture();
		}
	}

	{
		// Copy the game image to a surface in video memory

		D3DLOCKED_RECT lr;

		if (FAILED(pSurface->LockRect(&lr, NULL, 0))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't lock surface.\n"));
#endif
			return 1;
		}

		unsigned char* ps = pVidImage + nVidImageLeft * nVidImageBPP;
		unsigned char* pd = (unsigned char*)lr.pBits;
		int p = lr.Pitch;
		int s = nVidImageWidth * nVidImageBPP;

		for (int y = 0; y < nVidImageHeight; y++, pd += p, ps += nVidImagePitch) {
			memcpy(pd, ps, s);
		}

		if (kNetLua) {
			FBA_LuaGui(pd, nVidImageWidth, nVidImageHeight, nVidImageBPP, p);
		}

		pSurface->UnlockRect();
	}

	{
		// Copy the game image onto a texture for rendering

		RECT rect = { 0, 0, nVidImageWidth, nVidImageHeight };
		IDirect3DSurface9* pDest;

		if (FAILED(pTexture->GetSurfaceLevel(0, &pDest))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't get texture surface.\n"));
			return 1;
#endif
		}

		if (FAILED(pD3DDevice->StretchRect(pSurface, &rect, pDest, &rect, D3DTEXF_NONE))) {
#ifdef PRINT_DEBUG_INFO
			dprintf(_T("  * Error: Couldn't copy image.\n"));
#endif
		}

		pDest->Release();
	}

#ifdef ENABLE_PROFILING
	{
		// Force the D3D pipeline to be flushed

		D3DLVERTEX2* pVertexData;

		if (SUCCEEDED(pIntermediateVB->Lock(0, 4 * sizeof(D3DLVERTEX2), (void**)&pVertexData, 0))) {
			pIntermediateVB->Unlock();
		}

		ProfileProfileStart(2);
	}
#endif

	//pD3DDevice->SetRenderState(D3DRS_TEXTUREFACTOR, nVidScanIntensity);

	UINT nTotalPasses, nPass = 0;
	pEffect->Begin(&nTotalPasses, D3DXFX_DONOTSAVESTATE);

	if (nTotalPasses > 1) {
		IDirect3DSurface9* pPreviousTarget;
		IDirect3DSurface9* pNewTarget;

		pD3DDevice->GetRenderTarget(0, &pPreviousTarget);
		pIntermediateTexture->GetSurfaceLevel(0, &pNewTarget);
		pD3DDevice->SetRenderTarget(0, pNewTarget);

		D3DVIEWPORT9 vp;
		// Set the size of the image on the PC screen
		vp.X = 0;
		vp.Y = 0;
		vp.Width = nImageWidth;
		vp.Height = nTextureHeight;
		vp.MinZ = 0.0f;
		vp.MaxZ = 1.0f;
		pD3DDevice->SetViewport(&vp);

		pD3DDevice->BeginScene();

		pD3DDevice->SetFVF(D3DFVF_LVERTEX2);

		pEffect->BeginPass(nPass);
		pEffect->CommitChanges();

		pD3DDevice->SetStreamSource(0, pIntermediateVB, 0, sizeof(D3DLVERTEX2));
		pD3DDevice->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
		pEffect->EndPass();

		pD3DDevice->EndScene();

		pD3DDevice->SetRenderTarget(0, pPreviousTarget);

		RELEASE(pPreviousTarget);
		RELEASE(pNewTarget);

		nPass++;
	}

#if 0
	{
		// blit the intermediate texture to the screen

		RECT srect = { 0, 0, Dest.right - Dest.left, 256 };
		RECT drect = { 0, nMenuHeight, Dest.right - Dest.left, nMenuHeight + 256 };
		IDirect3DSurface9* pDest;
		IDirect3DSurface9* pSrc;

		pD3DDevice->GetRenderTarget(0, &pDest);
		pIntermediateTexture->GetSurfaceLevel(0, &pSrc);

		pD3DDevice->StretchRect(pSrc, &srect, pDest, &drect, D3DTEXF_NONE);

		pSrc->Release();
		pDest->Release();

		pEffect->End();

		return 0;
	}
#endif

#ifdef ENABLE_PROFILING
	{
		// Force the D3D pipeline to be flushed

		D3DLVERTEX2* pVertexData;

		if (SUCCEEDED(pIntermediateVB->Lock(0, 4 * sizeof(D3DLVERTEX2), (void**)&pVertexData, 0))) {
			pIntermediateVB->Unlock();
		}

		ProfileProfileEnd(2);
	}
	ProfileProfileStart(0);
#endif

	{
		D3DVIEWPORT9 vp;
		vp.X = Dest.left;
		vp.Y = Dest.top;
		vp.Width = Dest.right - Dest.left;
		vp.Height = Dest.bottom - Dest.top;
		vp.MinZ = 0.0f;
		vp.MaxZ = 1.0f;

		pD3DDevice->SetViewport(&vp);

		pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 0.0f, 0);

		pD3DDevice->BeginScene();

		pD3DDevice->SetFVF(D3DFVF_LVERTEX2);

		//	pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);

		pEffect->BeginPass(nPass);
		pEffect->CommitChanges();

		for (int y = 0; y < RENDER_STRIPS; y++) {
			pD3DDevice->SetStreamSource(0, pVB[y], 0, sizeof(D3DLVERTEX2));
			pD3DDevice->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
		}
		pEffect->EndPass();

		pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, bVidDX9Bilinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
		pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, bVidDX9Bilinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);

		// draw osd text
		dx9DrawOSD();

		pD3DDevice->EndScene();
	}

	pEffect->End();

#ifdef ENABLE_PROFILING
	{
		// Force the D3D pipeline to be flushed

		D3DLVERTEX2* pVertexData;

		if (SUCCEEDED(pVB[RENDER_STRIPS - 1]->Lock(0, 4 * sizeof(D3DLVERTEX2), (void**)&pVertexData, 0))) {
			pVB[RENDER_STRIPS - 1]->Unlock();
		}

		ProfileProfileEnd(0);
	}
#endif

	return 0;
}

// Run one frame and render the screen
static int dx9Frame(bool bRedraw)					// bRedraw = 0
{
	if (pVidImage == NULL) {
		return 1;
	}

	HRESULT nCoopLevel = pD3DDevice->TestCooperativeLevel();
	if (nCoopLevel != D3D_OK) {						// We've lost control of the screen
		if (nCoopLevel != D3DERR_DEVICENOTRESET) {
			return 1;
		}

		if (dx9Reset()) {
			return 1;
		}

		return 1;                                   // Skip this frame, pBurnDraw pointer not valid (dx9Reset() -> dx9SurfaceInit -> VidSAllocVidImage())
	}

#ifdef ENABLE_PROFILING
	//	ProfileProfileStart(0);
#endif

	if (bDrvOkay) {
		if (bRedraw) {								// Redraw current frame
			if (BurnDrvRedraw()) {
				BurnDrvFrame();						// No redraw function provided, advance one frame
			}
		}
		else {
			BurnDrvFrame();							// Run one frame and draw the screen
		}

		if ((BurnDrvGetFlags() & BDF_16BIT_ONLY) && pVidTransCallback)
			pVidTransCallback();
	}

	return 0;
}

// Paint the BlitFX surface onto the primary surface
static int dx9Paint(int bValidate)
{
	if (!bDrvOkay) {
		return 0;
	}

	if (pD3DDevice->TestCooperativeLevel()) {		// We've lost control of the screen
		return 1;
	}

	dx9Render();									// Copy the memory buffer to the directdraw buffer for later blitting

	pD3DDevice->PresentEx(NULL, NULL, NULL, NULL, 0);

	return 0;
}

// ----------------------------------------------------------------------------

static int dx9GetSettings(InterfaceInfo* pInfo)
{
	TCHAR szString[MAX_PATH] = _T("");

	if (nVidFullscreen) {
		if (bVidTripleBuffer) {
			IntInfoAddStringModule(pInfo, _T("Using a triple buffer"));
		}
		else {
			IntInfoAddStringModule(pInfo, _T("Using a double buffer"));
		}
	}
	else {
		IntInfoAddStringModule(pInfo, _T("Using D3DSWAPEFFECT_COPY to present the image"));
	}
	switch (DX9_FILTER) {
		case 1: {
			IntInfoAddStringModule(pInfo, _T("Applying linear filter"));
			break;
		}
		case 2: {
			_sntprintf(szString, MAX_PATH, _T("Applying cubic filter using VS1.1 & %s"), bUsePS14 ? _T("PS1.4") : _T("PS2.0"));
			IntInfoAddStringModule(pInfo, szString);

			if (bUsePS14) {
				IntInfoAddStringModule(pInfo, _T("Using high-performance implementation"));
				break;
			}

			switch (DX9_SHADERPRECISION) {
			case 0:
				IntInfoAddStringModule(pInfo, _T("Using single-pass reference implementation"));
				break;
			case 1:
				IntInfoAddStringModule(pInfo, _T("Using partial precision single-pass implementation"));
				break;
			case 2:
				IntInfoAddStringModule(pInfo, _T("Using full precision multi-pass implementation"));
				break;
			case 3:
				IntInfoAddStringModule(pInfo, _T("Using partial precision multi-pass implementation"));
				break;
			case 4:
				IntInfoAddStringModule(pInfo, _T("Using high-performance multi-pass implementation"));
				break;
			}

			if (DX9_USE_FPTEXTURE) {
				_sntprintf(szString, MAX_PATH, _T("Using floating-point textures where applicable"));
				IntInfoAddStringModule(pInfo, szString);
			}
			break;
		}
		default: {
			IntInfoAddStringModule(pInfo, _T("Applying point filter"));
		}
	}

	return 0;
}

// The Video Output plugin:
struct VidOut VidOutDX9 = { dx9Init, dx9Exit, dx9Frame, dx9Paint, dx9Scale, dx9GetSettings, _T("DirectX9 Experimental video output") };
//#else
//struct VidOut VidOutDX9 = { NULL, NULL, NULL, NULL, NULL, NULL, _T("DirectX9 Experimental video output") };
//#endif











// Direct3D9 video output
// rewritten by regret (Motion Blur source from VBA-M)

struct d3dvertex {
	float x, y, z, rhw;	//screen coords
	float u, v;			//texture coords
};

struct transp_vertex {
	float x, y, z, rhw;
	D3DCOLOR color;
	float u, v;
};

char *HardFXFilenames[] = {
	"ui/shaders/crt_aperture.fx",
	"ui/shaders/crt_caligari.fx",
	"ui/shaders/crt_cgwg_fast.fx",
	"ui/shaders/crt_easymode.fx",
	"ui/shaders/crt_standard.fx",
	"ui/shaders/crt_bicubic.fx",
	"ui/shaders/crt_cga.fx"
};

#undef D3DFVF_LVERTEX2
#define D3DFVF_LVERTEX2 (D3DFVF_XYZRHW | D3DFVF_TEX1)

IDirect3DTexture9* emuTexture;
static d3dvertex vertex[4];
static transp_vertex transpVertex[4];

D3DFORMAT textureFormat;

static int nPreScale = 0;
static int nPreScaleZoom = 0;
static int nPreScaleEffect = 0;

static int dx9AltScale(RECT* rect, int width, int height);

// Select optimal full-screen resolution
static int dx9AltSelectFullscreenMode(VidSDisplayScoreInfo* pScoreInfo)
{
	if (bVidArcaderes) {
		if (!VidSGetArcaderes((int*)&(pScoreInfo->nBestWidth), (int*)&(pScoreInfo->nBestHeight))) {
			return 1;
		}
	}
	else {
		pScoreInfo->nBestWidth = nVidWidth;
		pScoreInfo->nBestHeight = nVidHeight;
	}

	if (!bDrvOkay && (pScoreInfo->nBestWidth < 640 || pScoreInfo->nBestHeight < 480)) {
		return 1;
	}

	return 0;
}

// SF2HD: optional 1536x896 presentation surface (the game is still emulated at 384x224)
extern const unsigned int* Sf2hdGetFrame(int* pnWidth, int* pnHeight);
extern void Sf2hdReportPresented(int);
extern int Sf2hdWideView();
extern void Sf2hdZoomGeometry(float*,float*,float*);
extern float Sf2hdFollowAnchor(float);
extern float Sf2hdPresentAnchor(float); extern void Sf2hdResetCamera();
extern int Sf2hdOriginalView();
extern const unsigned int* Sf2hdGetHud();
extern const wchar_t* Sf2hdViewNotice();
#include <vector>
#include <string>
static std::vector<unsigned int> sf2hdHudUploaded;
static unsigned char sf2hdHudUploadedRows[896]={};
extern const unsigned char* Sf2hdGetHudRows();
static IDirect3DTexture9* sf2hdHudTexture = NULL;
static IDirect3DTexture9* sf2hdTexture = NULL;
#define SF2HD_TEXTURE_WIDTH 2048
#define SF2HD_TEXTURE_HEIGHT 1024


extern bool Sf2hdPerfEnabled(); extern double Sf2hdPerfNow(); extern void Sf2hdPerfMark(int,double); extern void Sf2hdPerfEnd(int,int);
// Anillo de timestamps D3D9: GetData SIN FLUSH, nunca espera al GPU.
struct SfPerfGpu { IDirect3DQuery9 *a,*b,*freq,*disjoint;bool pending;SfPerfGpu():a(NULL),b(NULL),freq(NULL),disjoint(NULL),pending(false){} };
static SfPerfGpu sfGpu[8];static int sfGpuNext=0,sfGpuActive=-1;static bool sfGpuUnsupported=false;
static void SfPerfGpuRelease(){for(int i=0;i<8;++i){RELEASE(sfGpu[i].a) RELEASE(sfGpu[i].b) RELEASE(sfGpu[i].freq) RELEASE(sfGpu[i].disjoint) sfGpu[i].pending=false;}sfGpuNext=0;sfGpuActive=-1;sfGpuUnsupported=false;}
static void SfPerfGpuBegin(){
 if(!Sf2hdPerfEnabled() || sfGpuUnsupported)return;
 SfPerfGpu &q=sfGpu[sfGpuNext];
 if(q.pending){UINT64 a=0,b=0,hz=0;BOOL disjoint=TRUE;
  if(q.disjoint->GetData(&disjoint,sizeof(disjoint),0)!=S_OK || q.freq->GetData(&hz,sizeof(hz),0)!=S_OK || q.b->GetData(&b,sizeof(b),0)!=S_OK || q.a->GetData(&a,sizeof(a),0)!=S_OK)return;
  if(!disjoint && hz && b>=a)Sf2hdPerfMark(10,double(b-a)*1000.0/double(hz));q.pending=false;
 }
 if(!q.a){if(FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP,&q.a)) || FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP,&q.b)) || FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ,&q.freq)) || FAILED(pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT,&q.disjoint))){SfPerfGpuRelease();sfGpuUnsupported=true;return;} }
 q.disjoint->Issue(D3DISSUE_BEGIN);q.a->Issue(D3DISSUE_END);sfGpuActive=sfGpuNext;
}
static void SfPerfGpuEnd(){if(sfGpuActive<0)return;SfPerfGpu &q=sfGpu[sfGpuActive];q.b->Issue(D3DISSUE_END);q.freq->Issue(D3DISSUE_END);q.disjoint->Issue(D3DISSUE_END);q.pending=true;sfGpuNext=(sfGpuActive+1)%8;sfGpuActive=-1;}

// ---- v24 LUZ (prueba): escenario por capas iluminado en la GPU. Ver sf2hd/<paquete de luz>/luz.hlsl y v24-luz\LEER-RESULTADO.txt.
// Solo presentacion: el sombreador recibe del adaptador las constantes del cuadro que se dibuja (Sf2hdGetLight); no guarda nada.
#include "../../../sf2hd/sf2hd_light_gpu.h"
#include "../../../sf2hd/sf2hd_idioma.h"
extern void Sf2hdSetLightGpuReady(int);
extern int Sf2hdWantsLitDump(); extern void Sf2hdLitDump(const void*,int,int,int);
struct Sf2hdLitGpu {
	bool tried, ok;
	IDirect3DTexture9* layer[10];          // cielo, nubes, piso, piso-n, avion, avion-nd, avion-g1, avion-g2, valla, valla-n
	IDirect3DTexture9 *fg, *aux, *rows, *rt, *sunvis, *glint, *blurh, *blurv;      // v24b: resplandor desenfocado en 3 pasadas
	IDirect3DPixelShader9 *ps, *psSun, *psGlint, *psBlurH, *psBlurV; IDirect3DVertexShader9* vs; IDirect3DVertexDeclaration9* decl; IDirect3DStateBlock9* saved;
	IDirect3DSurface9* dumpSurface;
	IDirect3DQuery9 *qa, *qb, *qf, *qd; bool qpending;
};
static Sf2hdLitGpu sfLit = {};
// v26e: Guile, resplandor de los destellos a 1/4 (si el sombreador trae glq_ps): media de 4 x 4 y dos pasadas cortas en 512 x 256, en vez de 768 x 896 y 768 x 448
static struct { IDirect3DTexture9* t[3]; IDirect3DPixelShader9* ps[3]; bool on; } sfLitQ = {};
extern int Sf2hdLightReflections();      // v26e: 0 = nivel de iluminacion MEDIA, sin los reflejos del piso
static IDirect3DTexture9* sf2hdPresentTexture = NULL;
// ---- v30f: LUZ MAS LIGERA. Mismo resultado con menos pixeles y menos cuentas. Solo con los luz.hlsl que traen la marca SF2HD_LUZ_LIGERA: con uno anterior,
// ese paquete recibe lo de siempre y no se recorta nada. Lo que el sombreador nuevo espera del motor, por paquete (sfLigA Guile, sfLigB Bison, sfLigC el resto):
//  - las luces en la textura de filas: texeles 224..239 = posicion, intensidad y emision; 240..255 = color. (Una tabla de constantes con indice variable es, en ps_3_0, una
//    cadena de comparaciones por pixel y por luz.)
//  - los niveles 2 y 3 del desenfoque de los reflejos a 1/4 de resolucion;
//  - Bison: los faroles ya en pantalla (c30..c37).
// Y con los tres paquetes nuevos (sfLigera): solo se pintan y se iluminan las filas que se ven, y la pasada final del camino generico va por zonas.
extern float Sf2hdLightRaysLevel(int); extern int Sf2hdCameraSteps();
static bool sfLigA = false, sfLigB = false, sfLigC = false, sfLigera = false;
static float sfVisY0 = 0.0f, sfVisY1 = 896.0f;      // filas del lienzo HD que se ven en este cuadro (16:9: tres cuartos)
static RECT sfTij = { 0, 0, 1536, 896 }, sfLuchCaja = { 1536, 896, 0, 0 };      // tijera puesta / caja de los dos luchadores en el cuadro que pinto la tarjeta
static bool SfLitLigera(const std::string& src) { return src.find("SF2HD_LUZ_LIGERA") != std::string::npos; }
static RECT SfFilas(int m) { RECT r = { 0, 0, 1536, 896 }; if (sfLigera) { r.top = max(0L, LONG(sfVisY0) - m); r.bottom = min(896L, LONG(sfVisY1) + 1 + m); if (r.top >= r.bottom) { r.top = 0; r.bottom = 896; } } return r; }
static void SfTijera(const RECT& r) { sfTij = r; pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE); pD3DDevice->SetScissorRect(&r); }
static void SfRetij() { if (!sfLigera) return; DWORD on = 0; pD3DDevice->GetRenderState(D3DRS_SCISSORTESTENABLE, &on); if (on) pD3DDevice->SetScissorRect(&sfTij); }      // SetRenderTarget deja la tijera en el destino entero: hay que volver a ponerla
static void SfLucesEnFilas(void* bits, const Sf2hdGpuLight* g, const float* col, bool lig) { memcpy(bits, g->rows, sizeof(g->rows)); if (lig) { memcpy((char*)bits + 224 * 16, g->lights, 256); memcpy((char*)bits + 240 * 16, col, 256); } }
static void SfLitLog(const char* text) { FILE* f = SfRegistroActivo() ? fopen("sf2hd/sf2hd.log", "a") : NULL; if (f) { fprintf(f, "sf2hd luz gpu: %s\n", text); fclose(f); } }
// v24v: particulas de impacto (definidas mas abajo, tras los tres pipelines de luz)
static void SfFxPass(IDirect3DTexture9* lit, const Sf2hdGpuLight* g, IDirect3DTexture9* aux, IDirect3DTexture9* rows, IDirect3DTexture9* map, float mapW, float mapH, float mapZ, float floorY);
static IDirect3DSurface9* SfFxDumpSurface(IDirect3DSurface9* def);
static void SfLitRelease()
{
	for (int i = 0; i < 10; ++i) RELEASE(sfLit.layer[i])
	RELEASE(sfLit.fg) RELEASE(sfLit.aux) RELEASE(sfLit.rows) RELEASE(sfLit.rt) RELEASE(sfLit.sunvis) RELEASE(sfLit.glint) RELEASE(sfLit.blurh) RELEASE(sfLit.blurv) RELEASE(sfLit.psGlint) RELEASE(sfLit.psBlurH) RELEASE(sfLit.psBlurV)
	for (int i = 0; i < 3; ++i) { RELEASE(sfLitQ.t[i]) RELEASE(sfLitQ.ps[i]) } sfLitQ.on = false;
	RELEASE(sfLit.ps) RELEASE(sfLit.psSun) RELEASE(sfLit.vs) RELEASE(sfLit.decl) RELEASE(sfLit.saved) RELEASE(sfLit.dumpSurface)
	RELEASE(sfLit.qa) RELEASE(sfLit.qb) RELEASE(sfLit.qf) RELEASE(sfLit.qd)
	sfLit.qpending = false;
	if (sfLit.ok) Sf2hdSetLightGpuReady(0);
	sfLit.tried = false; sfLit.ok = false; sfLigA = sfLigera = false;
}
// PNG -> textura D3DPOOL_DEFAULT via una textura de sistema temporal (no queda copia en la memoria del proceso de 32 bits).
static IDirect3DTexture9* SfLitLoadPng(const std::string& path)
{
	int w = 0, h = 0, comp = 0;
	unsigned char* px = stbi_load(path.c_str(), &w, &h, &comp, 4);
	if (!px) { SfLitLog(("no se pudo leer " + path).c_str()); return NULL; }
	IDirect3DTexture9 *sys = NULL, *tex = NULL;
	if (SUCCEEDED(pD3DDevice->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL))) {
		D3DLOCKED_RECT lr;
		if (SUCCEEDED(sys->LockRect(0, &lr, NULL, 0))) {
			for (int y = 0; y < h; ++y) { unsigned char* out = (unsigned char*)lr.pBits + y * lr.Pitch; const unsigned char* in = px + size_t(y) * w * 4;
				for (int x = 0; x < w; ++x) { out[x * 4 + 0] = in[x * 4 + 2]; out[x * 4 + 1] = in[x * 4 + 1]; out[x * 4 + 2] = in[x * 4 + 0]; out[x * 4 + 3] = in[x * 4 + 3]; } }
			sys->UnlockRect(0);
			if (FAILED(pD3DDevice->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, NULL)) || FAILED(pD3DDevice->UpdateTexture(sys, tex))) { RELEASE(tex) tex = NULL; }
		}
		sys->Release();
	}
	stbi_image_free(px);
	if (!tex) SfLitLog(("no se pudo crear la textura de " + path).c_str());
	return tex;
}
// v24p2: sombreadores ya compilados en cache (sf2hd/cache/sombreador-<hash de fuente+entrada+perfil>.bin). Compilar ps_3_0 con
// D3DX tardaba 3-5 s por paquete en el hilo de video al primer cuadro (la ventana parecia colgada). Si la fuente cambia, otro hash.
static bool SfCompile(const std::string& src, const char* entry, const char* profile, std::string& code, std::string& err)
{
	unsigned long long h = 1469598103934665603ULL;
	auto mix = [&](const char* q, size_t n) { for (size_t i = 0; i < n; ++i) { h ^= (unsigned char)q[i]; h *= 1099511628211ULL; } };
	mix(src.data(), src.size()); mix("|", 1); mix(entry, strlen(entry)); mix("|", 1); mix(profile, strlen(profile));
	char name[96]; sprintf(name, "sf2hd/cache/sombreador-%016llx.bin", h);
	FILE* f = fopen(name, "rb");
	if (f) { char buf[65536]; size_t n; code.clear(); while ((n = fread(buf, 1, sizeof(buf), f)) > 0) code.append(buf, n); fclose(f); if (code.size() >= 8 && code.size() % 4 == 0) return true; code.clear(); }
	LPD3DXBUFFER c = NULL, e = NULL;
	HRESULT hr = D3DXCompileShader(src.c_str(), (UINT)src.size(), NULL, NULL, entry, profile, D3DXSHADER_OPTIMIZATION_LEVEL3, &c, &e, NULL);
	if (FAILED(hr)) { err = e ? (const char*)e->GetBufferPointer() : "?"; if (e) e->Release(); if (c) c->Release(); return false; }
	code.assign((const char*)c->GetBufferPointer(), c->GetBufferSize()); c->Release(); if (e) e->Release();
	CreateDirectoryA("sf2hd/cache", NULL); std::string tmp = std::string(name) + ".tmp";
	f = fopen(tmp.c_str(), "wb"); if (f) { bool ok = fwrite(code.data(), 1, code.size(), f) == code.size(); fclose(f); if (ok) MoveFileExA(tmp.c_str(), name, MOVEFILE_REPLACE_EXISTING); else DeleteFileA(tmp.c_str()); }
	return true;
}
// v24p2: varias capas PNG decodificadas a la vez (un hilo por capa); la textura se crea luego en este hilo.
static void SfLitLoadPngs(const std::vector<std::string>& paths, std::vector<IDirect3DTexture9*>& out);
static void SfLitLoadPngs(const std::vector<std::string>& paths, std::vector<IDirect3DTexture9*>& out)
{
	struct Img { unsigned char* px = NULL; int w = 0, h = 0; }; std::vector<Img> im(paths.size()); std::vector<std::thread> th;
	for (size_t i = 0; i < paths.size(); ++i) th.emplace_back([&im, &paths, i]() { int comp = 0; im[i].px = stbi_load(paths[i].c_str(), &im[i].w, &im[i].h, &comp, 4); });
	for (auto& t : th) t.join();
	out.assign(paths.size(), NULL);
	for (size_t i = 0; i < paths.size(); ++i) {
		if (!im[i].px) { SfLitLog(("no se pudo leer " + paths[i]).c_str()); continue; }
		int w = im[i].w, h = im[i].h; IDirect3DTexture9 *sys = NULL, *tex = NULL;
		if (SUCCEEDED(pD3DDevice->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL))) {
			D3DLOCKED_RECT lr;
			if (SUCCEEDED(sys->LockRect(0, &lr, NULL, 0))) {
				for (int y = 0; y < h; ++y) { unsigned char* o = (unsigned char*)lr.pBits + y * lr.Pitch; const unsigned char* in = im[i].px + size_t(y) * w * 4;
					for (int x = 0; x < w; ++x) { o[x * 4 + 0] = in[x * 4 + 2]; o[x * 4 + 1] = in[x * 4 + 1]; o[x * 4 + 2] = in[x * 4 + 0]; o[x * 4 + 3] = in[x * 4 + 3]; } }
				sys->UnlockRect(0);
				if (FAILED(pD3DDevice->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, NULL)) || FAILED(pD3DDevice->UpdateTexture(sys, tex))) { RELEASE(tex) tex = NULL; }
			}
			sys->Release();
		}
		stbi_image_free(im[i].px); out[i] = tex;
		if (!tex) SfLitLog(("no se pudo crear la textura de " + paths[i]).c_str());
	}
}
// v25v: superficie de media resolucion a su medida. Si el sombreador trae la marca SF2HD_MEDIA_JUSTA (sus lecturas van divididas por el
// tamano nuevo), la intermedia (768x896 usados) es de 1024x1024 y la desenfocada (768x448) de 1024x512; con un sombreador anterior,
// 2048x1024 como antes. Potencias de 2 con margen: se leen los mismos texeles. Se ponen a cero la primera vez que se usan (el filtro del borde lee el
// margen), no al crearlas: asi la tarjeta no las reserva de verdad mientras no se pelee en ese escenario.
static bool SfLitTight(const std::string& src) { return src.find("SF2HD_MEDIA_JUSTA") != std::string::npos; }
static bool SfLitHalf(IDirect3DTexture9** tex, bool tight, bool blurred)
{
	return SUCCEEDED(pD3DDevice->CreateTexture(tight ? 1024 : 2048, tight && blurred ? 512 : 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, tex, NULL));
}
static bool sfLitCasc = false;      // v26e: Bison, desenfoque en cascada (si el sombreador trae cascadah_ps)
static bool sfLitZeroA = false, sfLitZeroB = false;      // ya puestas a cero (Guile / Bison) desde que se crearon
static void SfLitZero(IDirect3DSurface9* const* s, int n) { for (int i = 0; i < n; ++i) if (s[i]) pD3DDevice->ColorFill(s[i], NULL, 0); }
static bool SfLitInit(const char* dir)
{
	LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0); QueryPerformanceFrequency(&fq);
	static const char* names[10] = { "sky.png", "strip.png", "floor.png", "floor-n.png", "plane.png", "plane-nd.png", "plane-g1.png", "plane-g2.png", "fence.png", "fence-n.png" };
	{ std::vector<std::string> ps; for (int i = 0; i < 10; ++i) ps.push_back(std::string(dir) + names[i]); std::vector<IDirect3DTexture9*> tx; SfLitLoadPngs(ps, tx);
		bool all = true; for (int i = 0; i < 10; ++i) { sfLit.layer[i] = tx[size_t(i)]; if (!tx[size_t(i)]) all = false; } if (!all) return false; }
	std::string src; { FILE* f = fopen((std::string(dir) + "luz.hlsl").c_str(), "rb"); if (!f) { SfLitLog("falta luz.hlsl"); return false; }
		char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof(buf), f)) > 0) src.append(buf, n); fclose(f); }
	sfLigA = SfLitLigera(src); const bool tight = SfLitTight(src), quarter = src.find("glq_ps") != std::string::npos;
	if (FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLit.fg, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLit.aux, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(256, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_A32B32G32R32F, D3DPOOL_DEFAULT, &sfLit.rows, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLit.rt, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(1, 1, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLit.sunvis, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLit.glint, NULL)) ||
		(!quarter && (!SfLitHalf(&sfLit.blurh, tight, false) || !SfLitHalf(&sfLit.blurv, tight, true)))) { SfLitLog("no se pudieron crear las texturas dinamicas / de destino"); return false; }
	sfLitZeroA = false;
	if (quarter) { static const char* q[3] = { "glq_ps", "glqh_ps", "glqv_ps" };
		for (int k = 0; k < 3; ++k) { std::string code, err;
			if (FAILED(pD3DDevice->CreateTexture(512, 256, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitQ.t[k], NULL)) || !SfCompile(src, q[k], "ps_3_0", code, err) ||
				FAILED(pD3DDevice->CreatePixelShader((const DWORD*)code.data(), &sfLitQ.ps[k]))) { SfLitLog((std::string("no se pudo preparar ") + q[k] + ": " + err).c_str()); return false; } }
		sfLitQ.on = true; }
	struct { const char* entry; const char* profile; } progs[6] = { { "main_ps", "ps_3_0" }, { "sunvis_ps", "ps_3_0" }, { "vs_main", "vs_3_0" }, { "glint_ps", "ps_3_0" }, { "blurh_ps", "ps_3_0" }, { "blurv_ps", "ps_3_0" } };
	IDirect3DPixelShader9** psOut[6] = { &sfLit.ps, &sfLit.psSun, NULL, &sfLit.psGlint, &sfLit.psBlurH, &sfLit.psBlurV };
	for (int k = 0; k < (quarter ? 4 : 6); ++k) {
		std::string code, err;
		if (!SfCompile(src, progs[k].entry, progs[k].profile, code, err)) { SfLitLog((std::string("error al compilar ") + progs[k].entry + ": " + err).c_str()); return false; }
		HRESULT made = k == 2 ? pD3DDevice->CreateVertexShader((const DWORD*)code.data(), &sfLit.vs)
			: pD3DDevice->CreatePixelShader((const DWORD*)code.data(), psOut[k]);
		if (FAILED(made)) { SfLitLog("no se pudo crear el sombreador"); return false; }
	}
	D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
	if (FAILED(pD3DDevice->CreateVertexDeclaration(el, &sfLit.decl)) || FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfLit.saved))) { SfLitLog("no se pudo crear el estado"); return false; }
	QueryPerformanceCounter(&t1);
	char line[160]; sprintf(line, "listo en %.0f ms (10 capas, sombreadores ps_3_0%s)", double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart), tight ? ", media a medida" : ""); SfLitLog(line);
	return true;
}
static void SfLitUpload(IDirect3DTexture9* tex, const unsigned int* src, int w, int h)
{
	D3DLOCKED_RECT lr;
	if (FAILED(tex->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) return;
	for (int y = 0; y < h; ++y) memcpy((unsigned char*)lr.pBits + y * lr.Pitch, src + size_t(y) * w, size_t(w) * 4);
	tex->UnlockRect(0);
}
// ---- v24f: escenario de Bison al anochecer (paquete "bison"): escena -> eje del reflejo -> 3 desenfoques -> final ------------------
struct Sf2hdLitBison {
	bool tried, ok; int pack;
	IDirect3DTexture9 *s2, *refl, *fg, *aux, *rows, *scene, *axis, *tmp, *bl[3], *rt, *bg, *tmp2, *bgl[3], *obj, *tmp3, *objl[3];      // v24g: bg = fondo solo, obj = objetos premultiplicados
	IDirect3DPixelShader9 *psCompose, *psAxis, *psBlurH, *psBlurV, *psMain; IDirect3DVertexShader9* vs; IDirect3DVertexDeclaration9* decl; IDirect3DStateBlock9* saved;
	IDirect3DQuery9 *qa, *qb, *qf, *qd; bool qpending; IDirect3DSurface9* dumpSurface;
};
static Sf2hdLitBison sfLitB = {};
static void SfLitBRelease()
{
	RELEASE(sfLitB.s2) RELEASE(sfLitB.refl) RELEASE(sfLitB.fg) RELEASE(sfLitB.aux) RELEASE(sfLitB.rows) RELEASE(sfLitB.scene) RELEASE(sfLitB.axis) RELEASE(sfLitB.tmp)
	RELEASE(sfLitB.bl[0]) RELEASE(sfLitB.bl[1]) RELEASE(sfLitB.bl[2]) RELEASE(sfLitB.rt)
	RELEASE(sfLitB.bg) RELEASE(sfLitB.tmp2) RELEASE(sfLitB.bgl[0]) RELEASE(sfLitB.bgl[1]) RELEASE(sfLitB.bgl[2])
	RELEASE(sfLitB.obj) RELEASE(sfLitB.tmp3) RELEASE(sfLitB.objl[0]) RELEASE(sfLitB.objl[1]) RELEASE(sfLitB.objl[2])
	RELEASE(sfLitB.psCompose) RELEASE(sfLitB.psAxis) RELEASE(sfLitB.psBlurH) RELEASE(sfLitB.psBlurV) RELEASE(sfLitB.psMain) RELEASE(sfLitB.vs) RELEASE(sfLitB.decl) RELEASE(sfLitB.saved)
	RELEASE(sfLitB.qa) RELEASE(sfLitB.qb) RELEASE(sfLitB.qf) RELEASE(sfLitB.qd) RELEASE(sfLitB.dumpSurface)
	sfLitB.qpending = false; sfLitB.tried = false; sfLitB.ok = false; sfLigB = sfLigera = false;
}
static bool SfLitBInit(const char* dir)
{
	LARGE_INTEGER t0, t1, fq; QueryPerformanceCounter(&t0); QueryPerformanceFrequency(&fq);
	{ std::vector<std::string> ps; ps.push_back(std::string(dir) + "s2.png"); ps.push_back(std::string(dir) + "refl.png"); std::vector<IDirect3DTexture9*> tx; SfLitLoadPngs(ps, tx);
		sfLitB.s2 = tx[0]; sfLitB.refl = tx[1]; if (!sfLitB.s2 || !sfLitB.refl) return false; }
	std::string src; { FILE* f = fopen((std::string(dir) + "luz.hlsl").c_str(), "rb"); if (!f) { SfLitLog("bison: falta luz.hlsl"); return false; }
		char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof(buf), f)) > 0) src.append(buf, n); fclose(f); }
	const bool tight = SfLitTight(src), casc = tight && src.find("cascadah_ps") != std::string::npos; sfLitCasc = casc; sfLigB = casc && SfLitLigera(src);
	if (FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitB.fg, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitB.aux, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(256, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_A32B32G32R32F, D3DPOOL_DEFAULT, &sfLitB.rows, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitB.scene, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 2, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitB.axis, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitB.bg, NULL)) ||
		!SfLitHalf(&sfLitB.tmp2, tight, casc) ||
		!SfLitHalf(&sfLitB.bgl[0], tight, true) ||
		!SfLitHalf(&sfLitB.bgl[1], tight, true) ||
		!SfLitHalf(&sfLitB.bgl[2], tight, true) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitB.obj, NULL)) ||
		!SfLitHalf(&sfLitB.tmp3, tight, casc) ||
		!SfLitHalf(&sfLitB.objl[0], tight, true) ||
		!SfLitHalf(&sfLitB.objl[1], tight, true) ||
		!SfLitHalf(&sfLitB.objl[2], tight, true) ||
		!SfLitHalf(&sfLitB.tmp, tight, casc) ||
		!SfLitHalf(&sfLitB.bl[0], tight, true) ||
		!SfLitHalf(&sfLitB.bl[1], tight, true) ||
		!SfLitHalf(&sfLitB.bl[2], tight, true) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitB.rt, NULL))) { SfLitLog("bison: no se pudieron crear las texturas"); return false; }
	sfLitZeroB = false;
	struct { const char* entry; const char* profile; } progs[6] = { { "compose_ps", "ps_3_0" }, { "axis_ps", "ps_3_0" }, { casc ? "cascadah_ps" : "blurh_ps", "ps_3_0" }, { casc ? "cascadav_ps" : "blurv_ps", "ps_3_0" }, { "main_ps", "ps_3_0" }, { "vs_main", "vs_3_0" } };
	IDirect3DPixelShader9** psOut[6] = { &sfLitB.psCompose, &sfLitB.psAxis, &sfLitB.psBlurH, &sfLitB.psBlurV, &sfLitB.psMain, NULL };
	for (int k = 0; k < 6; ++k) {
		std::string code, err;
		if (!SfCompile(src, progs[k].entry, progs[k].profile, code, err)) { SfLitLog((std::string("bison: error al compilar ") + progs[k].entry + ": " + err).c_str()); return false; }
		HRESULT made = k == 5 ? pD3DDevice->CreateVertexShader((const DWORD*)code.data(), &sfLitB.vs) : pD3DDevice->CreatePixelShader((const DWORD*)code.data(), psOut[k]);
		if (FAILED(made)) { SfLitLog("bison: no se pudo crear el sombreador"); return false; }
	}
	D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
	if (FAILED(pD3DDevice->CreateVertexDeclaration(el, &sfLitB.decl)) || FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfLitB.saved))) return false;
	QueryPerformanceCounter(&t1);
	char line[160]; sprintf(line, "bison listo en %.0f ms%s", double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart), tight ? " (media a medida)" : ""); SfLitLog(line);
	return true;
}
static void SfLitUpload(IDirect3DTexture9* tex, const unsigned int* src, int w, int h);
// v25y FASE 5: cuadro pintado en la tarjeta: los sombreadores de luz leen estas superficies en vez de subir los tres lienzos (NULL = los del procesador)
static IDirect3DTexture9 *sfCardFg = NULL, *sfCardAux = NULL, *sfCardBehind = NULL;
static bool SfLitPresentB(const unsigned int* frame, const Sf2hdGpuLight* g)
{
	double perfUpload = Sf2hdPerfNow();
	IDirect3DTexture9 *fgTex = sfCardFg ? sfCardFg : sfLitB.fg, *auxTex = sfCardFg ? sfCardAux : sfLitB.aux;      // v25y FASE 5
	if (!sfCardFg) { SfLitUpload(sfLitB.fg, frame, 1536, 896); SfLitUpload(sfLitB.aux, g->aux, 1536, 896); }
	{ D3DLOCKED_RECT lr; if (SUCCEEDED(sfLitB.rows->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { SfLucesEnFilas(lr.pBits, g, &g->lcol[0][0], sfLigB); sfLitB.rows->UnlockRect(0); } }
	Sf2hdPerfMark(5, Sf2hdPerfNow() - perfUpload);
	if (Sf2hdPerfEnabled()) {
		if (!sfLitB.qa) { pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfLitB.qa); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfLitB.qb); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &sfLitB.qf); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &sfLitB.qd); }
		if (sfLitB.qpending && sfLitB.qa && sfLitB.qb && sfLitB.qf && sfLitB.qd) { UINT64 a = 0, b = 0, hz = 0; BOOL dj = TRUE;
			if (sfLitB.qd->GetData(&dj, sizeof(dj), 0) == S_OK && sfLitB.qf->GetData(&hz, sizeof(hz), 0) == S_OK && sfLitB.qb->GetData(&b, sizeof(b), 0) == S_OK && sfLitB.qa->GetData(&a, sizeof(a), 0) == S_OK) {
				if (!dj && hz && b >= a) Sf2hdPerfMark(12, double(b - a) * 1000.0 / double(hz)); sfLitB.qpending = false; } }
	}
	bool timing = Sf2hdPerfEnabled() && sfLitB.qa && !sfLitB.qpending;
	sfLitB.saved->Capture();
	IDirect3DSurface9 *back = NULL, *sScene = NULL, *sAxis = NULL, *sTmp = NULL, *sBl[3] = { NULL, NULL, NULL }, *sOut = NULL, *sBg = NULL, *sTmp2 = NULL, *sBgl[3] = { NULL, NULL, NULL }, *sObj = NULL, *sTmp3 = NULL, *sObjl[3] = { NULL, NULL, NULL };
	pD3DDevice->GetRenderTarget(0, &back);
	sfLitB.scene->GetSurfaceLevel(0, &sScene); sfLitB.axis->GetSurfaceLevel(0, &sAxis); sfLitB.tmp->GetSurfaceLevel(0, &sTmp); sfLitB.rt->GetSurfaceLevel(0, &sOut);
	for (int k = 0; k < 3; ++k) { sfLitB.bl[k]->GetSurfaceLevel(0, &sBl[k]); sfLitB.bgl[k]->GetSurfaceLevel(0, &sBgl[k]); sfLitB.objl[k]->GetSurfaceLevel(0, &sObjl[k]); }
	sfLitB.bg->GetSurfaceLevel(0, &sBg); sfLitB.tmp2->GetSurfaceLevel(0, &sTmp2); sfLitB.obj->GetSurfaceLevel(0, &sObj); sfLitB.tmp3->GetSurfaceLevel(0, &sTmp3);
	if (!sfLitZeroB) { IDirect3DSurface9* z[12] = { sTmp, sTmp2, sTmp3, sBl[0], sBl[1], sBl[2], sBgl[0], sBgl[1], sBgl[2], sObjl[0], sObjl[1], sObjl[2] }; SfLitZero(z, 12); sfLitZeroB = true; }
	if (timing) { sfLitB.qd->Issue(D3DISSUE_BEGIN); sfLitB.qa->Issue(D3DISSUE_END); }
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	for (int i = 0; i < 16; ++i) {
		DWORD filter = (i <= 2 || i == 5 || i == 6 || i == 10) ? D3DTEXF_POINT : D3DTEXF_LINEAR;
		pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, filter); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, filter); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
		pD3DDevice->SetTexture(i, NULL);
	}
	pD3DDevice->SetPixelShaderConstantF(0, &g->c[0][0], 10);
	pD3DDevice->SetPixelShaderConstantF(10, &g->lights[0][0], 16);
	pD3DDevice->SetPixelShaderConstantF(26, &g->top[0][0], 3);      // v24g: luz superior de los luchadores
	pD3DDevice->SetPixelShaderConstantF(30, &g->extra[0][0], 8);
	if (sfLigB) { float e[8][4]; memcpy(e, &g->extra[0][0], sizeof(e)); const int n = min(8, int(g->c[4][2] + 0.5f)); const float* q = &g->rows[0][0];      // v30f: faroles en px de salida, con el desplazamiento de su fila; antes lo repetia cada pixel
		for (int l = 0; l < n; ++l) { const float hy = e[l][1] - 4.0f * g->c[0][0], fila = (hy + 0.5f) / 4.0f - 0.5f; const int r0 = int(max(0.0f, min(223.0f, floorf(fila)))), r1 = min(r0 + 1, 223); const float t = max(0.0f, min(1.0f, fila - r0));
			e[l][0] = (e[l][0] - 4.0f * (q[r0 * 4] + (q[r1 * 4] - q[r0 * 4]) * t)) * 1.25f; e[l][1] = hy * 1.25f - 20.0f; }
		pD3DDevice->SetPixelShaderConstantF(30, &e[0][0], 8); }
	const bool mirror = Sf2hdLightReflections() != 0; if (!mirror) { float cb[4]; memcpy(cb, &g->c[3][0], sizeof(cb)); cb[1] = 0.0f; pD3DDevice->SetPixelShaderConstantF(3, cb, 1); }      // v26e: nivel MEDIA, cB.y = fuerza del reflejo
	pD3DDevice->SetPixelShaderConstantF(70, &g->lcol[0][0], 16);      // v24t: color de cada poder
	pD3DDevice->SetVertexDeclaration(sfLitB.decl); pD3DDevice->SetVertexShader(sfLitB.vs);
	const float quad[16] = { -1, 1, 0.5f, 1, 1, 1, 0.5f, 1, -1, -1, 0.5f, 1, 1, -1, 0.5f, 1 };
	auto pass = [&](IDirect3DSurface9* target, DWORD w, DWORD h, IDirect3DPixelShader9* ps) {
		D3DVIEWPORT9 vp = { 0, 0, w, h, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, target); pD3DDevice->SetViewport(&vp);
		SfRetij(); pD3DDevice->SetPixelShader(ps); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16); };
	pD3DDevice->BeginScene();
	pD3DDevice->SetTexture(0, fgTex); pD3DDevice->SetTexture(1, auxTex); pD3DDevice->SetTexture(2, sfLitB.rows); pD3DDevice->SetTexture(3, sfLitB.s2); pD3DDevice->SetTexture(4, sfLitB.refl);
	if (mirror) { pD3DDevice->SetRenderTarget(1, sBg); pD3DDevice->SetRenderTarget(2, sObj); }
	if (sfLigera) SfTijera(SfFilas(24));      // v30f
	pass(sScene, 1536, 896, sfLitB.psCompose); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);                                   // 1) escena iluminada + fondo solo + objetos (v24g: 3 salidas)
	pD3DDevice->SetRenderTarget(1, NULL); pD3DDevice->SetRenderTarget(2, NULL);
	pD3DDevice->SetTexture(5, sfLitB.scene);
	if (mirror) {      // v26e: sin reflejo no hacen falta ni el eje ni los desenfoques
	pD3DDevice->SetTexture(10, sfLitB.obj);
	pass(sAxis, 1536, 2, sfLitB.psAxis);                                         // 2) bases de objetos y horizonte por columna
	static const float sig[3][2] = { { 1.6f, 4.0f }, { 4.0f, 11.2f }, { 8.0f, 27.2f } };
	if (sfLitCasc) {      // v26e: cada nivel sale del anterior. Solo las filas que el reflejo puede leer: base de objeto >= 560 -> fila 2 x 560 - 896 = 224 (112 a media resolucion)
		static const float pz[6][3] = { { 1.6f, 2, 2 }, { 1.95f, 1, 5 }, { 1.83f, 1.5f, 3 }, { 5.23f, 2, 6 }, { 3.46f, 2, 4 }, { 12.4f, 5, 6 } };      // sigma, paso, N en texeles de la entrada: nivel 1 H, V; nivel 2 H, V; nivel 3 H, V
		const RECT rh = { 0, 70, 768, 448 }, rv = { 0, 112, 768, 448 }, qh = { 0, 35, 384, 224 }, qv = { 0, 56, 384, 224 }; pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
		static const float pq[6][4] = { { 1.6f, 2, 2, 1 }, { 1.95f, 1, 5, 0 }, { 1.83f, 1.5f, 3, 2 }, { 2.615f, 1, 6, 3 }, { 1.73f, 1, 4, 3 }, { 6.2f, 2.5f, 6, 3 } };      // v30f: niveles 2 y 3 a 1/4; el cuarto valor: 1 = entrada completa, 2 = de media a 1/4, 3 = 1/4
		for (int e = 0; e < 6; ++e) { const int k = e / 2; const bool v = (e & 1) != 0; const bool q4 = sfLigB && k > 0; float ch[4] = { pz[e][0], pz[e][1], pz[e][2], e == 0 ? 1.0f : 0.0f }; if (sfLigB) memcpy(ch, pq[e], sizeof(ch));
			pD3DDevice->SetPixelShaderConstantF(5, ch, 1); sfTij = q4 ? (v ? qv : qh) : v ? rv : rh; pD3DDevice->SetScissorRect(&sfTij);
			pD3DDevice->SetTexture(15, v ? sfLitB.tmp : k ? sfLitB.bl[k - 1] : sfLitB.scene); pD3DDevice->SetTexture(14, v ? sfLitB.tmp2 : k ? sfLitB.bgl[k - 1] : sfLitB.bg); pD3DDevice->SetTexture(13, v ? sfLitB.tmp3 : k ? sfLitB.objl[k - 1] : sfLitB.obj);
			pD3DDevice->SetRenderTarget(1, v ? sBgl[k] : sTmp2); pD3DDevice->SetRenderTarget(2, v ? sObjl[k] : sTmp3); pass(v ? sBl[k] : sTmp, q4 ? 384 : 768, q4 ? 224 : 448, v ? sfLitB.psBlurV : sfLitB.psBlurH);
			pD3DDevice->SetRenderTarget(1, NULL); pD3DDevice->SetRenderTarget(2, NULL); for (int i = 13; i < 16; ++i) pD3DDevice->SetTexture(i, NULL); }
		pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	} else for (int k = 0; k < 3; ++k) {                                                // 3) desenfoques (media resolucion)
		float ch[4] = { sig[k][0], sig[k][1], 0, 0 }; pD3DDevice->SetPixelShaderConstantF(5, ch, 1);
		pD3DDevice->SetTexture(15, sfLitB.scene); pD3DDevice->SetTexture(14, sfLitB.bg); pD3DDevice->SetTexture(13, sfLitB.obj); pD3DDevice->SetRenderTarget(1, sTmp2); pD3DDevice->SetRenderTarget(2, sTmp3);
		pass(sTmp, 768, 896, sfLitB.psBlurH); pD3DDevice->SetRenderTarget(1, NULL); pD3DDevice->SetRenderTarget(2, NULL); pD3DDevice->SetTexture(15, NULL); pD3DDevice->SetTexture(14, NULL); pD3DDevice->SetTexture(13, NULL);
		pD3DDevice->SetTexture(15, sfLitB.tmp); pD3DDevice->SetTexture(14, sfLitB.tmp2); pD3DDevice->SetTexture(13, sfLitB.tmp3); pD3DDevice->SetRenderTarget(1, sBgl[k]); pD3DDevice->SetRenderTarget(2, sObjl[k]);
		pass(sBl[k], 768, 448, sfLitB.psBlurV); pD3DDevice->SetRenderTarget(1, NULL); pD3DDevice->SetRenderTarget(2, NULL); pD3DDevice->SetTexture(15, NULL); pD3DDevice->SetTexture(14, NULL); pD3DDevice->SetTexture(13, NULL);
	}
	pD3DDevice->SetTexture(6, sfLitB.axis); pD3DDevice->SetTexture(7, sfLitB.bl[0]); pD3DDevice->SetTexture(8, sfLitB.bl[1]); pD3DDevice->SetTexture(9, sfLitB.bl[2]);
	pD3DDevice->SetTexture(3, sfLitB.bgl[0]); pD3DDevice->SetTexture(14, sfLitB.bgl[1]); pD3DDevice->SetTexture(15, sfLitB.bgl[2]);
	pD3DDevice->SetTexture(10, sfLitB.obj); pD3DDevice->SetTexture(11, sfLitB.objl[0]); pD3DDevice->SetTexture(12, sfLitB.objl[1]); pD3DDevice->SetTexture(13, sfLitB.objl[2]);
	}
	if (sfLigera) SfTijera(SfFilas(0));      // v30f
	pass(sOut, 1536, 896, sfLitB.psMain); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);                                        // 4) reflejo + estelas + tonemap
	pD3DDevice->EndScene();
	if (timing) { sfLitB.qb->Issue(D3DISSUE_END); sfLitB.qf->Issue(D3DISSUE_END); sfLitB.qd->Issue(D3DISSUE_END); sfLitB.qpending = true; }
	SfFxPass(sfLitB.rt, g, auxTex, sfLitB.rows, sfLitB.refl, 3412.0f, 1152.0f, g->fx_s2y, 640.0f);      // v24v: particulas de impacto
	pD3DDevice->SetRenderTarget(0, back);
	for (int i = 0; i < 16; ++i) pD3DDevice->SetTexture(i, NULL);
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL);
	sfLitB.saved->Apply();
	if (Sf2hdWantsLitDump()) {
		if (!sfLitB.dumpSurface) pD3DDevice->CreateOffscreenPlainSurface(2048, 1024, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sfLitB.dumpSurface, NULL);
		D3DLOCKED_RECT lr;
		IDirect3DSurface9* ds = SfFxDumpSurface(sOut);
		if (sfLitB.dumpSurface && ds && SUCCEEDED(pD3DDevice->GetRenderTargetData(ds, sfLitB.dumpSurface)) && SUCCEEDED(sfLitB.dumpSurface->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
			Sf2hdLitDump(lr.pBits, 1536, 896, lr.Pitch); sfLitB.dumpSurface->UnlockRect(); }
		if (ds) ds->Release();
	}
	if (back) back->Release(); if (sScene) sScene->Release(); if (sAxis) sAxis->Release(); if (sTmp) sTmp->Release(); if (sOut) sOut->Release();
	for (int k = 0; k < 3; ++k) { if (sBl[k]) sBl[k]->Release(); if (sBgl[k]) sBgl[k]->Release(); }
	if (sBg) sBg->Release(); if (sTmp2) sTmp2->Release(); if (sObj) sObj->Release(); if (sTmp3) sTmp3->Release();
	for (int k = 0; k < 3; ++k) if (sObjl[k]) sObjl[k]->Release();
	return true;
}

#include <map>
// ---- v24i: luchadores iluminados en los escenarios sin paquete propio (pipeline "fighters"): una sola pasada ----------------
// La CPU compone el cuadro HD entero como la v23J; el sombreador solo re-ilumina los pixeles de luchador (aux) y deja el resto igual.
struct Sf2hdLitGeneric { bool tried, ok; IDirect3DTexture9 *fg, *aux, *rt; IDirect3DPixelShader9* ps; IDirect3DVertexShader9* vs; IDirect3DVertexDeclaration9* decl;
	IDirect3DStateBlock9* saved; IDirect3DQuery9 *qa, *qb, *qf, *qd; bool qpending; IDirect3DSurface9* dumpSurface;
	// v24q: reflejo planar (si el sombreador trae axis_ps/mirror_ps/rblur_ps): eje por columna -> escenario y luchadores reflejados
	// (pantalla completa, fp16) -> 3 niveles de desenfoque alargado (media resolucion) -> main_ps los mezcla en el piso.
	bool rok; IDirect3DTexture9 *behind, *rows, *axis, *mir[2], *tmp[2], *lev[3][2]; IDirect3DPixelShader9 *psAxis, *psMirror, *psBlur;
	std::map<int, IDirect3DTexture9*> maps; std::map<int, std::pair<int, int>> mapSize;
	// v24s: sol del Buda: mapa de S1 (cielo + ruido) y patrones por configuracion; fuente y rayos a 1/4, visibilidad 1x1
	bool sok; std::map<int, IDirect3DTexture9*> sunMaps, sunLuts; std::map<int, std::pair<int, int>> sunSize; IDirect3DTexture9 *sunSrc, *sunRays, *sunVis;
	IDirect3DPixelShader9 *psSunSrc, *psSunRays, *psSunVis;
	std::map<int, IDirect3DTexture9*> rayMaps; std::map<int, std::pair<int, int>> raySize;      // v24y: rayos de Blanka (sin pasadas: los lee main_ps en s14)
	std::map<int, IDirect3DPixelShader9*> var; IDirect3DPixelShader9* psCopia; int limpio;      // v30f: main_ps sin lo que cada escenario no usa / copia del cuadro / primera fila (+1) de la ultima limpieza de los reflejos
};
static Sf2hdLitGeneric sfLitC = {};
static void SfLitCRelease()
{
	RELEASE(sfLitC.fg) RELEASE(sfLitC.aux) RELEASE(sfLitC.rt) RELEASE(sfLitC.ps) RELEASE(sfLitC.vs) RELEASE(sfLitC.decl) RELEASE(sfLitC.saved)
	RELEASE(sfLitC.behind) RELEASE(sfLitC.rows) RELEASE(sfLitC.axis) RELEASE(sfLitC.psAxis) RELEASE(sfLitC.psMirror) RELEASE(sfLitC.psBlur)
	for (int k = 0; k < 2; ++k) { RELEASE(sfLitC.mir[k]) RELEASE(sfLitC.tmp[k]) for (int l = 0; l < 3; ++l) RELEASE(sfLitC.lev[l][k]) }
	for (auto& m : sfLitC.maps) RELEASE(m.second)
	sfLitC.maps.clear(); sfLitC.mapSize.clear(); sfLitC.rok = false;
	for (auto& m : sfLitC.sunMaps) RELEASE(m.second) for (auto& m : sfLitC.sunLuts) RELEASE(m.second)
	sfLitC.sunMaps.clear(); sfLitC.sunLuts.clear(); sfLitC.sunSize.clear(); sfLitC.sok = false;
	RELEASE(sfLitC.sunSrc) RELEASE(sfLitC.sunRays) RELEASE(sfLitC.sunVis) RELEASE(sfLitC.psSunSrc) RELEASE(sfLitC.psSunRays) RELEASE(sfLitC.psSunVis)
	for (auto& m : sfLitC.rayMaps) RELEASE(m.second)
	sfLitC.rayMaps.clear(); sfLitC.raySize.clear();
	for (auto& v : sfLitC.var) RELEASE(v.second) sfLitC.var.clear(); RELEASE(sfLitC.psCopia) sfLitC.limpio = 0; sfLigC = sfLigera = false;
	RELEASE(sfLitC.qa) RELEASE(sfLitC.qb) RELEASE(sfLitC.qf) RELEASE(sfLitC.qd) RELEASE(sfLitC.dumpSurface)
	sfLitC.qpending = false; sfLitC.tried = false; sfLitC.ok = false;
}
// v30f: el sombreador generico lleva dentro el rio de Blanka, el mar de Ken, el bano de Honda, el sol del Buda y los reflejos, y en cada pixel preguntaba que toca. Aqui se compila
// una variante por combinacion con las respuestas ya puestas. Se preparan al cargar, nunca durante una pelea: si falta una o no compila, se usa el sombreador completo.
static int SfVarClave(bool bla, bool ken, bool hon, bool sol, bool refl) { return int(bla) | ken << 1 | hon << 2 | sol << 3 | refl << 4; }
static void SfVarPrepara(const std::string& src, int clave)
{
	if (sfLitC.var.count(clave)) return; const bool bla = clave & 1, ken = clave & 2, hon = clave & 4, sol = clave & 8, refl = clave & 16; std::string s = src, code, err; bool todo = true;
	auto pon = [&](const char* a, const char* b) { const size_t k = s.find(a); if (k == std::string::npos) todo = false; else s.replace(k, strlen(a), b); };
	pon("#define BLA (cY0.x > 0.0 && cY4.w < 1.5)", bla ? "#define BLA true" : "#define BLA false"); pon("#define KEN (cY0.x > 0.0 && cY4.w > 2.5)", ken ? "#define KEN true" : "#define KEN false");
	pon("#define HON (cY0.x > 0.0 && cY4.w >= 1.5 && cY4.w < 2.5)", hon ? "#define HON true" : "#define HON false");
	if (!sol) pon("if (cS0.x > 0.0 && mat != 9.0", "if (false && mat != 9.0"); if (!bla && !hon) pon("if (cY0.x > 0.0 && cY4.w < 2.5 && mat != 9.0)", "if (false)");
	if (!refl) { pon("if (cR0.x > 0.0 && h.y >= cR0.y && (mat == 6.0 || mat == 1.0 || mat == 0.0)) o =", "if (false) o ="); pon("[branch] if (cR0.x > 0.0 && abs(cR2.x - 0.777) < 0.001", "[branch] if (false"); }
	IDirect3DPixelShader9* ps = NULL; if (todo && (!SfCompile(s, "main_ps", "ps_3_0", code, err) || FAILED(pD3DDevice->CreatePixelShader((const DWORD*)code.data(), &ps)))) ps = NULL;
	char l[120]; sprintf(l, "luz ligera: variante %d %s", clave, ps ? "lista" : "NO disponible (queda el sombreador completo)"); SfLitLog(l); sfLitC.var[clave] = ps;
}
static bool SfLitCInit(const char* dir)
{
	if (FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitC.fg, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitC.aux, NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitC.rt, NULL))) { SfLitLog("luchadores: no se pudieron crear las texturas"); return false; }
	std::string src; { FILE* f = fopen((std::string(dir) + "luz.hlsl").c_str(), "rb"); if (!f) { SfLitLog("luchadores: falta luz.hlsl"); return false; }
		char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof(buf), f)) > 0) src.append(buf, n); fclose(f); }
	sfLigC = SfLitLigera(src); if (FAILED(pD3DDevice->CreateTexture(256, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_A32B32G32R32F, D3DPOOL_DEFAULT, &sfLitC.rows, NULL))) { SfLitLog("luchadores: no se pudo crear la textura de filas"); return false; }      // v30f: tambien sin reflejo (lleva las luces)
	for (int k = 0; k < 2; ++k) {
		std::string code, err;
		if (!SfCompile(src, k ? "vs_main" : "main_ps", k ? "vs_3_0" : "ps_3_0", code, err)) { SfLitLog((std::string("luchadores: error al compilar: ") + err).c_str()); return false; }
		HRESULT made = k ? pD3DDevice->CreateVertexShader((const DWORD*)code.data(), &sfLitC.vs) : pD3DDevice->CreatePixelShader((const DWORD*)code.data(), &sfLitC.ps);
		if (FAILED(made)) return false;
	}
	D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
	if (FAILED(pD3DDevice->CreateVertexDeclaration(el, &sfLitC.decl)) || FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfLitC.saved))) return false;
	// v24q: reflejo planar. Solo si el sombreador lo trae y alguna configuracion declara su mascara; si algo falla, sin reflejo.
	sfLitC.rok = false;
	if (src.find("mirror_ps") != std::string::npos) {
		bool ok = true; int n = Sf2hdLightPackCount();
		for (int i = 0; i < n && ok; ++i) { const char* mp = Sf2hdLightReflMap(i); if (!mp) continue;
			int w = 0, h = 0, c = 0; if (stbi_info(mp, &w, &h, &c)) sfLitC.mapSize[i] = std::make_pair(w, h);
			IDirect3DTexture9* t = SfLitLoadPng(mp); if (!t) { ok = false; break; } sfLitC.maps[i] = t; }
		if (ok && !sfLitC.maps.empty()) {
			ok = SUCCEEDED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfLitC.behind, NULL)) &&
				SUCCEEDED(pD3DDevice->CreateTexture(2048, 2, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.axis, NULL));
			for (int k = 0; k < 2 && ok; ++k) {
				ok = SUCCEEDED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.mir[k], NULL)) &&
					SUCCEEDED(pD3DDevice->CreateTexture(1024, 512, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.tmp[k], NULL));
				for (int l = 0; l < 3 && ok; ++l) ok = SUCCEEDED(pD3DDevice->CreateTexture(1024, 512, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.lev[l][k], NULL)); }
			const char* entries[3] = { "axis_ps", "mirror_ps", "rblur_ps" }; IDirect3DPixelShader9** outs[3] = { &sfLitC.psAxis, &sfLitC.psMirror, &sfLitC.psBlur };
			for (int k = 0; k < 3 && ok; ++k) { std::string code, err;      // v24p2: cache de sombreadores
				if (!SfCompile(src, entries[k], "ps_3_0", code, err)) { SfLitLog((std::string("reflejo: error al compilar ") + entries[k] + ": " + err).c_str()); ok = false; }
				else ok = SUCCEEDED(pD3DDevice->CreatePixelShader((const DWORD*)code.data(), outs[k])); }
		}
		sfLitC.rok = ok && !sfLitC.maps.empty();
		char line[160]; sprintf(line, "reflejo planar %s (%d mascaras)", sfLitC.rok ? "listo" : "NO disponible", (int)sfLitC.maps.size()); SfLitLog(line);
	}
	// v24s: sol del Buda (si el sombreador trae sus pasadas y alguna configuracion declara "sol")
	sfLitC.sok = false;
	if (src.find("sol_src_ps") != std::string::npos) {
		bool ok = true; int n = Sf2hdLightPackCount();
		for (int i = 0; i < n && ok; ++i) { const char* mp = Sf2hdLightSunMap(i); const char* lp = Sf2hdLightSunLut(i); if (!mp || !lp) continue;
			int w = 0, h = 0, c = 0; if (stbi_info(mp, &w, &h, &c)) sfLitC.sunSize[i] = std::make_pair(w, h);
			IDirect3DTexture9* t = SfLitLoadPng(mp); IDirect3DTexture9* l = SfLitLoadPng(lp); if (!t || !l) { RELEASE(t) RELEASE(l) ok = false; break; }
			sfLitC.sunMaps[i] = t; sfLitC.sunLuts[i] = l; }
		if (ok && !sfLitC.sunMaps.empty()) {
			ok = SUCCEEDED(pD3DDevice->CreateTexture(512, 256, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.sunSrc, NULL)) &&
				SUCCEEDED(pD3DDevice->CreateTexture(512, 256, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.sunRays, NULL)) &&
				SUCCEEDED(pD3DDevice->CreateTexture(1, 1, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfLitC.sunVis, NULL));
			const char* entries[3] = { "sol_src_ps", "sol_rays_ps", "sol_vis_ps" }; IDirect3DPixelShader9** outs[3] = { &sfLitC.psSunSrc, &sfLitC.psSunRays, &sfLitC.psSunVis };
			for (int k = 0; k < 3 && ok; ++k) { std::string code, err;
				if (!SfCompile(src, entries[k], "ps_3_0", code, err)) { SfLitLog((std::string("sol: error al compilar ") + entries[k] + ": " + err).c_str()); ok = false; }
				else ok = SUCCEEDED(pD3DDevice->CreatePixelShader((const DWORD*)code.data(), outs[k])); }
		}
		sfLitC.sok = ok && !sfLitC.sunMaps.empty();
		char line[160]; sprintf(line, "sol del Buda %s (%d mapas)", sfLitC.sok ? "listo" : "NO disponible", (int)sfLitC.sunMaps.size()); SfLitLog(line);
	}
	// v24y: rayos de Blanka: un mapa por configuracion que los declare (el sombreador los aplica si c86.x > 0)
	if (src.find("cY0") != std::string::npos) { int n = Sf2hdLightPackCount();
		for (int i = 0; i < n; ++i) { const char* mp = Sf2hdLightRaysMap(i); if (!mp) continue; int w = 0, h = 0, c = 0;
			IDirect3DTexture9* t = SfLitLoadPng(mp); if (!t || !stbi_info(mp, &w, &h, &c)) { RELEASE(t) SfLitLog("rayos: mapa ilegible"); continue; }
			sfLitC.rayMaps[i] = t; sfLitC.raySize[i] = std::make_pair(w, h); }
		char line[96]; sprintf(line, "rayos de luz: %d mapas", (int)sfLitC.rayMaps.size()); SfLitLog(line); }
	if (sfLigC) {      // v30f: las variantes de los escenarios que hay, y la copia
		for (int i = 0, n = Sf2hdLightPackCount(); i < n; ++i) if (Sf2hdLightPackDirAt(i) && strcmp(Sf2hdLightPackKind(i), "fighters") == 0) {
			const bool y = sfLitC.rayMaps.count(i) != 0, bla = y && Sf2hdLightRaysLevel(i) < 1.5f, ken = y && Sf2hdLightRaysLevel(i) > 2.5f;
			SfVarPrepara(src, SfVarClave(bla, ken, y && !bla && !ken, sfLitC.sok && sfLitC.sunMaps.count(i), sfLitC.rok && sfLitC.maps.count(i))); }
		std::string code, err; if (!SfCompile("sampler2D sFg : register(s0); float4 copia_ps(float2 v : VPOS) : COLOR { return float4(tex2Dlod(sFg, float4((floor(v) + 0.5) / float2(2048, 1024), 0, 0)).rgb, 1.0); }", "copia_ps", "ps_3_0", code, err) || FAILED(pD3DDevice->CreatePixelShader((const DWORD*)code.data(), &sfLitC.psCopia))) sfLitC.psCopia = NULL; }
	SfLitLog("luchadores listo");
	return true;
}
// v30f: pasada final. Donde el sombreador completo devuelve el cuadro tal cual (fondo sin luchadores, sin poderes en pantalla y sin nada que mover) basta con copiarlo.
template <class P> static void SfFinalC(IDirect3DSurface9* sOut, const Sf2hdGpuLight* g, bool refl, bool sun, P& pass)
{
	IDirect3DPixelShader9* ps = sfLitC.ps; const RECT f = SfFilas(0); const bool y = g->rays_on && sfLitC.rayMaps.find(g->pack) != sfLitC.rayMaps.end(), bla = y && g->rays[4][3] < 1.5f, ken = y && g->rays[4][3] > 2.5f, hon = y && !bla && !ken;
	if (sfLigC) { auto v = sfLitC.var.find(SfVarClave(bla, ken, hon, sun, refl)); if (v != sfLitC.var.end() && v->second) ps = v->second; }
	if (!sfLigera) { pass(sOut, 1536, 896, ps); return; }
	if (!sfCardFg || !sfLitC.psCopia || bla || ken || hon || sun || g->c[6][3] > 0.0f || g->nlights > int(g->c[8][1] + 0.5f)) { SfTijera(f); pass(sOut, 1536, 896, ps); }      // todo el cuadro: agua, sol, reflejo debil o poderes (o pinto el procesador y no hay caja)
	else {
		const LONG piso = refl ? max(f.top, min(f.bottom, LONG(floorf(g->refl[0][1])))) : f.bottom;      // del piso mojado para abajo, completo
		RECT c = { max(0L, sfLuchCaja.left - 6), max(f.top, sfLuchCaja.top - 6), min(1536L, sfLuchCaja.right + 6), min(piso, sfLuchCaja.bottom + 6) }; if (c.left >= c.right || c.top >= c.bottom) { c.left = c.right = 0; c.top = c.bottom = f.top; }      // 6 px: el borde suavizado
		auto zona = [&](LONG x0, LONG y0, LONG x1, LONG y1, IDirect3DPixelShader9* q) { if (x0 >= x1 || y0 >= y1) return; const RECT r = { x0, y0, x1, y1 }; SfTijera(r); pass(sOut, 1536, 896, q); };
		zona(0, f.top, 1536, c.top, sfLitC.psCopia); zona(0, c.top, c.left, c.bottom, sfLitC.psCopia); zona(c.right, c.top, 1536, c.bottom, sfLitC.psCopia); zona(0, c.bottom, 1536, piso, sfLitC.psCopia); zona(c.left, c.top, c.right, c.bottom, ps); zona(0, piso, 1536, f.bottom, ps); }
	pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
}
static bool SfLitPresentC(const unsigned int* frame, const Sf2hdGpuLight* g)
{
	double perfUpload = Sf2hdPerfNow();
	IDirect3DTexture9 *fgTex = sfCardFg ? sfCardFg : sfLitC.fg, *auxTex = sfCardFg ? sfCardAux : sfLitC.aux, *behindTex = sfCardFg ? sfCardBehind : sfLitC.behind;      // v25y FASE 5
	if (!sfCardFg) { SfLitUpload(sfLitC.fg, frame, 1536, 896); SfLitUpload(sfLitC.aux, g->aux, 1536, 896); }
	Sf2hdPerfMark(5, Sf2hdPerfNow() - perfUpload);
	if (Sf2hdPerfEnabled()) {
		if (!sfLitC.qa) { pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfLitC.qa); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfLitC.qb); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &sfLitC.qf); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &sfLitC.qd); }
		if (sfLitC.qpending && sfLitC.qa && sfLitC.qb && sfLitC.qf && sfLitC.qd) { UINT64 a = 0, b = 0, hz = 0; BOOL dj = TRUE;
			if (sfLitC.qd->GetData(&dj, sizeof(dj), 0) == S_OK && sfLitC.qf->GetData(&hz, sizeof(hz), 0) == S_OK && sfLitC.qb->GetData(&b, sizeof(b), 0) == S_OK && sfLitC.qa->GetData(&a, sizeof(a), 0) == S_OK) {
				if (!dj && hz && b >= a) Sf2hdPerfMark(12, double(b - a) * 1000.0 / double(hz)); sfLitC.qpending = false; } }
	}
	bool timing = Sf2hdPerfEnabled() && sfLitC.qa && !sfLitC.qpending;
	sfLitC.saved->Capture();
	IDirect3DSurface9 *back = NULL, *sOut = NULL; pD3DDevice->GetRenderTarget(0, &back); sfLitC.rt->GetSurfaceLevel(0, &sOut);
	if (timing) { sfLitC.qd->Issue(D3DISSUE_BEGIN); sfLitC.qa->Issue(D3DISSUE_END); }
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	for (int i = 0; i < 2; ++i) {
		pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_POINT); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_POINT); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
	}
	pD3DDevice->SetTexture(0, fgTex); pD3DDevice->SetTexture(1, auxTex);
	pD3DDevice->SetPixelShaderConstantF(0, &g->c[0][0], 10);
	pD3DDevice->SetPixelShaderConstantF(10, &g->lights[0][0], 16);
	pD3DDevice->SetPixelShaderConstantF(26, &g->top[0][0], 3);
	pD3DDevice->SetPixelShaderConstantF(30, &g->extra[0][0], 16);
	pD3DDevice->SetPixelShaderConstantF(46, &g->zone[0][0], 8);      // v24n: zona de sombra del piso
	// v24q: reflejo planar si este cuadro lo pide y su mascara esta cargada; si no, c56.x = 0 (sin reflejo)
	auto mapIt = sfLitC.maps.find(g->pack); bool refl = sfLitC.rok && g->refl_on && g->behind && mapIt != sfLitC.maps.end();
	{ float rc[8][4]; memcpy(rc, g->refl, sizeof(rc)); if (!refl) rc[0][0] = 0.0f;
		else { auto sz = sfLitC.mapSize[g->pack]; rc[4][0] = float(sz.first); rc[4][1] = float(sz.second); }
		pD3DDevice->SetPixelShaderConstantF(56, &rc[0][0], 8); }
	const bool mirror = refl && Sf2hdLightReflections() != 0;      // v26e: en el nivel MEDIA el piso conserva mascara, sombras y charcos, pero sin espejo: fuerza 0 y sin sus pasadas
	if (refl && !mirror) { float r0[4], r2[4]; memcpy(r0, g->refl[0], sizeof(r0)); memcpy(r2, g->refl[2], sizeof(r2)); r0[3] = 0.0f; r2[2] = 0.0f; pD3DDevice->SetPixelShaderConstantF(56, r0, 1); pD3DDevice->SetPixelShaderConstantF(58, r2, 1); }
	pD3DDevice->SetVertexDeclaration(sfLitC.decl); pD3DDevice->SetVertexShader(sfLitC.vs);
	const float quad[16] = { -1, 1, 0.5f, 1, 1, 1, 0.5f, 1, -1, -1, 0.5f, 1, 1, -1, 0.5f, 1 };
	auto pass = [&](IDirect3DSurface9* target, DWORD w, DWORD h, IDirect3DPixelShader9* ps) {
		D3DVIEWPORT9 v = { 0, 0, w, h, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, target); pD3DDevice->SetViewport(&v);
		SfRetij(); pD3DDevice->SetPixelShader(ps); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16); };
	auto samp = [&](int i, bool linear) { DWORD f = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
		pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, f); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, f); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE); };
	// v24s: sol del Buda
	auto sunIt = sfLitC.sunMaps.find(g->pack); bool sun = sfLitC.sok && g->sun_on && sunIt != sfLitC.sunMaps.end();
	{ float sc[3][4]; memcpy(sc, g->sun, sizeof(sc)); if (!sun) sc[0][0] = 0.0f; else { auto sz = sfLitC.sunSize[g->pack]; sc[1][2] = float(sz.first); sc[1][3] = float(sz.second); }
		pD3DDevice->SetPixelShaderConstantF(64, &sc[0][0], 3); }
	pD3DDevice->BeginScene();
	if (sun) {
		for (int i = 2; i < 16; ++i) samp(i, i != 10);      // 10 = visibilidad 1x1 (punto)
		IDirect3DSurface9 *sSrc = NULL, *sRays = NULL, *sVis = NULL; sfLitC.sunSrc->GetSurfaceLevel(0, &sSrc); sfLitC.sunRays->GetSurfaceLevel(0, &sRays); sfLitC.sunVis->GetSurfaceLevel(0, &sVis);
		pD3DDevice->SetTexture(8, sunIt->second); pD3DDevice->SetTexture(11, sfLitC.sunLuts[g->pack]);
		pass(sSrc, 384, 224, sfLitC.psSunSrc);                                                  // 1) fuente de los rayos (1/4)
		pass(sVis, 1, 1, sfLitC.psSunVis);                                                      // 2) visibilidad del sol
		pD3DDevice->SetTexture(12, sfLitC.sunSrc); pass(sRays, 384, 224, sfLitC.psSunRays);     // 3) difuminado radial
		pD3DDevice->SetTexture(12, NULL); pD3DDevice->SetTexture(9, sfLitC.sunRays); pD3DDevice->SetTexture(10, sfLitC.sunVis);
		if (sSrc) sSrc->Release(); if (sRays) sRays->Release(); if (sVis) sVis->Release();
	}
	if (sfLigC) { D3DLOCKED_RECT lr; if (SUCCEEDED(sfLitC.rows->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { SfLucesEnFilas(lr.pBits, g, &g->extra[0][0], true); sfLitC.rows->UnlockRect(0); } samp(3, false); pD3DDevice->SetTexture(3, sfLitC.rows); }      // v30f
	if (refl) {
		double perfUp = Sf2hdPerfNow();
		if (!sfCardFg) SfLitUpload(sfLitC.behind, g->behind, 1536, 896);
		if (!sfLigC) { D3DLOCKED_RECT lr; if (SUCCEEDED(sfLitC.rows->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { memcpy(lr.pBits, g->rows, sizeof(g->rows)); sfLitC.rows->UnlockRect(0); } }
		Sf2hdPerfMark(5, Sf2hdPerfNow() - perfUp + 0.0);
		for (int i = 2; i < 16; ++i) samp(i, i >= 4 && i != 5);      // 2 behind, 3 filas, 5 eje: punto; 4 mascara y 6..15 reflejos: bilineal
		IDirect3DSurface9 *sAxis = NULL, *sMir[2] = { NULL, NULL }, *sTmp[2] = { NULL, NULL }, *sLev[3][2] = {};
		sfLitC.axis->GetSurfaceLevel(0, &sAxis);
		for (int k = 0; k < 2; ++k) { sfLitC.mir[k]->GetSurfaceLevel(0, &sMir[k]); sfLitC.tmp[k]->GetSurfaceLevel(0, &sTmp[k]); for (int l = 0; l < 3; ++l) sfLitC.lev[l][k]->GetSurfaceLevel(0, &sLev[l][k]); }
		pD3DDevice->SetTexture(2, behindTex); pD3DDevice->SetTexture(3, sfLitC.rows); pD3DDevice->SetTexture(4, mapIt->second);
		if (mirror) {
		pass(sAxis, 1536, 1, sfLitC.psAxis);
		// v24y: el reflejo solo se usa desde la fila del piso (cR0.y) hacia abajo y el desenfoque en cascada alcanza < 190 px HD hacia arriba:
		// las pasadas de espejo y desenfoque se limitan (tijera) a las filas >= piso - 256, y lo de arriba se deja a 0 cada cuadro (es lo que
		// el espejo escribe sobre el piso). Mismo resultado en las filas que se leen; ~la mitad de pixeles (Vega, Ryu, Ken, Balrog).
		int ry0 = (int)floorf(g->refl[0][1]) - 256; if (ry0 < 0) ry0 = 0; if (ry0 > 896) ry0 = 896; const int ry1 = ry0 / 2;
		auto clearTop = [&](IDirect3DSurface9* s, DWORD w, DWORD h, int rows) { if (!s || rows <= 0) return; D3DVIEWPORT9 v = { 0, 0, w, h, 0.0f, 1.0f };
			pD3DDevice->SetRenderTarget(0, s); pD3DDevice->SetViewport(&v); D3DRECT r = { 0, 0, (LONG)w, rows }; pD3DDevice->Clear(1, &r, D3DCLEAR_TARGET, 0, 1.0f, 0); };
		if (!sfLigera || sfLitC.limpio != ry0 + 1) for (int k = 0; k < 2; ++k) { clearTop(sMir[k], 2048, 1024, ry0); clearTop(sTmp[k], 1024, 512, ry1); for (int l = 0; l < 3; ++l) clearTop(sLev[l][k], 1024, 512, ry1); }
		sfLitC.limpio = ry0 + 1;      // v30f: con la tijera puesta nadie vuelve a escribir ahi arriba; se repite solo si el piso cambia de fila
		const RECT scFull = { 0, ry0, 1536, 896 }, scHalf = { 0, ry1, 768, 448 }, scQ = { 0, ry1 / 2, 384, 224 };
		SfTijera(scFull);                                                    // 1) eje del escenario por columna
		pD3DDevice->SetTexture(5, sfLitC.axis);
		pD3DDevice->SetRenderTarget(1, sMir[1]); pass(sMir[0], 1536, 896, sfLitC.psMirror); pD3DDevice->SetRenderTarget(1, NULL); SfTijera(scHalf);   // 2) escenario y luchadores reflejados
		// 3) desenfoque ALARGADO en vertical, en cascada: sigma total (px HD) = 0,8 x (1,4 10) (2,2 28) (3,2 64) de la referencia 1920
		static const float tot[4][2] = { { 0.0f, 0.0f }, { 1.12f, 8.0f }, { 1.76f, 22.4f }, { 2.56f, 51.2f } };
		for (int l = 0; l < 3; ++l) {
			float sx = sqrtf(tot[l + 1][0] * tot[l + 1][0] - tot[l][0] * tot[l][0]), sy = sqrtf(tot[l + 1][1] * tot[l + 1][1] - tot[l][1] * tot[l][1]);
			IDirect3DTexture9 *inA = l ? sfLitC.lev[l - 1][0] : sfLitC.mir[0], *inB = l ? sfLitC.lev[l - 1][1] : sfLitC.mir[1];
			const bool q4 = sfLigC && l > 0; const DWORD aw = q4 ? 384 : 768, ah = q4 ? 224 : 448; SfTijera(q4 ? scQ : scHalf);      // v30f: niveles 2 y 3 a 1/4 (100 mas en las muestras se lo dice al sombreador)
			float inScale = l ? (q4 && l == 2 ? 0.25f : 0.5f) : 1.0f, inW = l ? 1024.0f : 2048.0f, inH = l ? 512.0f : 1024.0f;
			// horizontal (sale a media resolucion): c54 = direccion (px de salida HD), paso, taps; c55 = sigma (px HD), escala de entrada, tamano
			float h0[4] = { 1, 0, q4 && l == 2 ? 4.0f : l == 2 ? 2.4f : 2.0f, (l == 2 && !q4 ? 2.0f : 1.0f) + (q4 ? 100.0f : 0.0f) }, h1[4] = { sx, inScale, inW, inH };      // v26e: 3-5 muestras (el filtro bilineal cubre las de en medio); antes 7-11
			pD3DDevice->SetPixelShaderConstantF(54, h0, 1); pD3DDevice->SetPixelShaderConstantF(55, h1, 1);
			pD3DDevice->SetTexture(14, inA); pD3DDevice->SetTexture(15, inB); pD3DDevice->SetRenderTarget(1, sTmp[1]); pass(sTmp[0], aw, ah, sfLitC.psBlur);
			pD3DDevice->SetRenderTarget(1, NULL); pD3DDevice->SetTexture(14, NULL); pD3DDevice->SetTexture(15, NULL);
			static const float paso[3][2] = { { 4.0f, 5.0f }, { 11.0f, 5.0f }, { 26.0f, 4.0f } }; float v0[4] = { 0, 1, paso[l][0], paso[l][1] + (q4 ? 100.0f : 0.0f) }, v1[4] = { sy, q4 ? 0.25f : 0.5f, 1024.0f, 512.0f };
			pD3DDevice->SetPixelShaderConstantF(54, v0, 1); pD3DDevice->SetPixelShaderConstantF(55, v1, 1);
			pD3DDevice->SetTexture(14, sfLitC.tmp[0]); pD3DDevice->SetTexture(15, sfLitC.tmp[1]); pD3DDevice->SetRenderTarget(1, sLev[l][1]); pass(sLev[l][0], aw, ah, sfLitC.psBlur);
			pD3DDevice->SetRenderTarget(1, NULL); pD3DDevice->SetTexture(14, NULL); pD3DDevice->SetTexture(15, NULL);
		}
		pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		pD3DDevice->SetTexture(6, sfLitC.mir[0]); pD3DDevice->SetTexture(7, sfLitC.mir[1]);
		for (int l = 0; l < 3; ++l) { pD3DDevice->SetTexture(8 + 2 * l, sfLitC.lev[l][0]); pD3DDevice->SetTexture(9 + 2 * l, sfLitC.lev[l][1]); }
		}
		if (sAxis) sAxis->Release(); for (int k = 0; k < 2; ++k) { if (sMir[k]) sMir[k]->Release(); if (sTmp[k]) sTmp[k]->Release(); for (int l = 0; l < 3; ++l) if (sLev[l][k]) sLev[l][k]->Release(); }
	}
	{ auto ryIt = sfLitC.rayMaps.find(g->pack); bool rays = g->rays_on && ryIt != sfLitC.rayMaps.end(); float yc[5][4]; memcpy(yc, g->rays, sizeof(yc));      // v24y: rayos de Blanka
		if (!rays) yc[0][0] = 0.0f; else { yc[2][2] = float(sfLitC.raySize[g->pack].first); yc[2][3] = float(sfLitC.raySize[g->pack].second); pD3DDevice->SetTexture(14, ryIt->second); samp(14, true); }
		pD3DDevice->SetPixelShaderConstantF(86, &yc[0][0], 5); }
	SfFinalC(sOut, g, refl, sun, pass);                                                            // final (luz de los luchadores + reflejo)
	pD3DDevice->EndScene();
	if (timing) { sfLitC.qb->Issue(D3DISSUE_END); sfLitC.qf->Issue(D3DISSUE_END); sfLitC.qd->Issue(D3DISSUE_END); sfLitC.qpending = true; }
	{ float mw = 0, mh = 0; if (refl) { auto sz = sfLitC.mapSize[g->pack]; mw = float(sz.first); mh = float(sz.second); }      // v24v: particulas de impacto
		SfFxPass(sfLitC.rt, g, auxTex, refl ? sfLitC.rows : NULL, refl ? mapIt->second : NULL, mw, mh, refl ? g->refl[0][2] : 0.0f, refl ? g->refl[0][1] : 0.0f); }
	pD3DDevice->SetRenderTarget(0, back);
	for (int i = 0; i < 16; ++i) pD3DDevice->SetTexture(i, NULL); pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL);
	sfLitC.saved->Apply();
	if (Sf2hdWantsLitDump()) {
		if (!sfLitC.dumpSurface) pD3DDevice->CreateOffscreenPlainSurface(2048, 1024, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sfLitC.dumpSurface, NULL);
		D3DLOCKED_RECT lr;
		IDirect3DSurface9* ds = SfFxDumpSurface(sOut);
		if (sfLitC.dumpSurface && ds && SUCCEEDED(pD3DDevice->GetRenderTargetData(ds, sfLitC.dumpSurface)) && SUCCEEDED(sfLitC.dumpSurface->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
			Sf2hdLitDump(lr.pBits, 1536, 896, lr.Pitch); sfLitC.dumpSurface->UnlockRect(); }
		if (ds) ds->Release();
	}
	if (back) back->Release(); if (sOut) sOut->Release();
	return true;
}

// ---- v24v: PARTICULAS DE IMPACTO (sf2hd/<tabla de emisivos>/particulas.hlsl). Solo presentacion y sin estado: las primitivas del
// cuadro llegan calculadas por el nucleo (funcion pura de la RAM, el suelo y la camara del cuadro). Si el cuadro no trae primitivas
// ni bajadas no se ejecuta nada y se presenta el cuadro iluminado tal cual (identico a la v24u).
// Pasadas: 1) primitivas -> acumulador 0 (emision rgb + opacidad), aditivo; 2) primitivas reflejadas en su linea del suelo ->
// rgb del acumulador 1 y centros blancos -> su alfa; 3) composicion sobre el cuadro iluminado -> rt (lo que se presenta y se vuelca).
struct Sf2hdFxGpu { bool tried, ok; IDirect3DTexture9 *acc[2], *rt; IDirect3DPixelShader9 *ps, *psB, *psComp; IDirect3DVertexShader9* vs; IDirect3DVertexDeclaration9* decl;
	IDirect3DQuery9 *qa, *qb, *qf, *qd; bool qpending; IDirect3DTexture9* out; };
static Sf2hdFxGpu sfFx = {};
static std::vector<float> sfFxVerts; static std::vector<WORD> sfFxIdx;
static void SfFxRelease()
{
	RELEASE(sfFx.acc[0]) RELEASE(sfFx.acc[1]) RELEASE(sfFx.rt) RELEASE(sfFx.ps) RELEASE(sfFx.psB) RELEASE(sfFx.psComp) RELEASE(sfFx.vs) RELEASE(sfFx.decl)
	RELEASE(sfFx.qa) RELEASE(sfFx.qb) RELEASE(sfFx.qf) RELEASE(sfFx.qd)
	sfFx.qpending = false; sfFx.tried = false; sfFx.ok = false; sfFx.out = NULL;
}
static bool SfFxInit()
{
	const char* path = Sf2hdLightFxShader(); if (!path) return false;
	std::string src; { FILE* f = fopen(path, "rb"); if (!f) { SfLitLog("particulas: falta el sombreador"); return false; }
		char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof(buf), f)) > 0) src.append(buf, n); fclose(f); }
	// el acumulador en coma flotante necesita mezcla aditiva sobre A16B16G16R16F
	D3DDEVICE_CREATION_PARAMETERS cp; D3DDISPLAYMODE dm;
	if (pD3D && SUCCEEDED(pD3DDevice->GetCreationParameters(&cp)) && SUCCEEDED(pD3D->GetAdapterDisplayMode(cp.AdapterOrdinal, &dm)) &&
		FAILED(pD3D->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, dm.Format, D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING, D3DRTYPE_TEXTURE, D3DFMT_A16B16G16R16F))) {
		SfLitLog("particulas: la tarjeta no mezcla sobre A16B16G16R16F; sin particulas"); return false; }
	if (FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfFx.acc[0], NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &sfFx.acc[1], NULL)) ||
		FAILED(pD3DDevice->CreateTexture(2048, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sfFx.rt, NULL))) { SfLitLog("particulas: no se pudieron crear las texturas"); return false; }
	struct { const char* entry; const char* profile; } progs[4] = { { "fx_vs", "vs_3_0" }, { "fx_ps", "ps_3_0" }, { "fxb_ps", "ps_3_0" }, { "comp_ps", "ps_3_0" } };
	IDirect3DPixelShader9** psOut[4] = { NULL, &sfFx.ps, &sfFx.psB, &sfFx.psComp };
	for (int k = 0; k < 4; ++k) { std::string code, err;
		if (!SfCompile(src, progs[k].entry, progs[k].profile, code, err)) { SfLitLog((std::string("particulas: error al compilar ") + progs[k].entry + ": " + err).c_str()); return false; }
		HRESULT made = k == 0 ? pD3DDevice->CreateVertexShader((const DWORD*)code.data(), &sfFx.vs) : pD3DDevice->CreatePixelShader((const DWORD*)code.data(), psOut[k]);
		if (FAILED(made)) { SfLitLog("particulas: no se pudo crear el sombreador"); return false; } }
	D3DVERTEXELEMENT9 el[] = { { 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, { 0, 16, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		{ 0, 32, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1 }, { 0, 48, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2 }, D3DDECL_END() };
	if (FAILED(pD3DDevice->CreateVertexDeclaration(el, &sfFx.decl))) return false;
	SfLitLog("particulas de impacto listas");
	return true;
}
// Compone las particulas sobre el cuadro iluminado `lit` (1536x896). rows / map = filas y mascara del piso del pipeline (modo 1 o 2);
// mapW, mapH = tamano de la mascara; mapZ = periodo HD (modo 1) o Scroll2 vertical nativo (modo 2); floorY = primera fila HD del piso.
// Deja en sfFx.out la textura a presentar (NULL = el cuadro iluminado sin tocar). Se llama con el estado del pipeline ya guardado.
static void SfFxPass(IDirect3DTexture9* lit, const Sf2hdGpuLight* g, IDirect3DTexture9* aux, IDirect3DTexture9* rows, IDirect3DTexture9* map, float mapW, float mapH, float mapZ, float floorY)
{
	sfFx.out = NULL;
	if (!g || (g->fx_n <= 0 && g->fx_ndips <= 0)) return;
	if (!sfFx.tried) { sfFx.tried = true; sfFx.ok = SfFxInit(); if (!sfFx.ok) { SfFxRelease(); sfFx.tried = true; } }
	if (!sfFx.ok) return;
	int mode = (rows && map) ? int(g->fx_par[3] + 0.5f) : 0; const float gain = g->fx_par[0];
	// vertices: 3 lotes (directas, reflejadas, centros blancos); cada primitiva es un rectangulo que cubre su halo
	sfFxVerts.clear(); int cnt[3] = { 0, 0, 0 };
	auto put = [&](float x1, float y1, float x0, float y0, float r, float I, float pl, float hq, float cr, float cg, float cb, float w, float R) {
		float ax = (x0 < x1 ? x0 : x1) - R, bx = (x0 > x1 ? x0 : x1) + R, ay = (y0 < y1 ? y0 : y1) - R, by = (y0 > y1 ? y0 : y1) + R;
		if (bx <= 0 || ax >= 1536 || by <= 0 || ay >= 896) return false;
		const float cx[4] = { ax, bx, ax, bx }, cy[4] = { ay, ay, by, by };
		for (int k = 0; k < 4; ++k) { float v[16] = { cx[k] / 768.0f - 1.0f, 1.0f - cy[k] / 448.0f, 0.5f, 1.0f, x1, y1, x0, y0, r, I, pl, hq, cr, cg, cb, w }; sfFxVerts.insert(sfFxVerts.end(), v, v + 16); }
		return true; };
	for (int pass = 0; pass < 3; ++pass) { if (pass == 1 && !mode) continue;
		for (int i = 0; i < g->fx_n; ++i) { const float* q = g->fx_quads + i * 13; float I = q[5] * gain, r = q[4] < 0.6f ? 0.6f : q[4]; if (I <= 0.004f) continue;
			const bool estela = q[10] >= 9.5f; if (estela && pass) continue;      // v25h: las estelas no se reflejan ni tienen centro blanco (y su rectangulo no lleva halo)
			if (estela) { if (put(q[0], q[1], q[2], q[3], r, I, q[10], q[12], q[6], q[7], q[8], q[11], r * 2.7f + 3.0f)) ++cnt[0]; }
			else if (pass == 0) { if (put(q[0], q[1], q[2], q[3], r, I, q[10], q[12], q[6], q[7], q[8], q[11], r * 8.28f + 3.0f)) ++cnt[0]; }
			else if (pass == 1) { float s = q[9], d = s - 0.5f * (q[1] + q[3]); if (d < 0) d = 0; float Ir = I * expf(-d / 150.0f) * g->fx_par[1]; if (Ir < 0.01f) continue;      // reflejada en SU linea del suelo
				if (put(q[0], 2.0f * s - q[1], q[2], 2.0f * s - q[3], r, Ir, q[10], q[12], q[6], q[7], q[8], q[11], r * 8.28f + 3.0f)) ++cnt[1]; }
			else if (q[11] > 0) { if (put(q[0], q[1], q[2], q[3], r, I, q[10], q[12], q[6], q[7], q[8], q[11], r * 1.7f + 2.0f)) ++cnt[2]; } } }
	int total = cnt[0] + cnt[1] + cnt[2]; if (total > 16000) return;
	if ((int)sfFxIdx.size() < total * 6) { int n0 = (int)sfFxIdx.size() / 6; sfFxIdx.resize(size_t(total) * 6);
		for (int k = n0; k < total; ++k) { WORD b = WORD(k * 4); WORD* o = &sfFxIdx[size_t(k) * 6]; o[0] = b; o[1] = b + 1; o[2] = b + 2; o[3] = b + 2; o[4] = b + 1; o[5] = b + 3; } }
	if (Sf2hdPerfEnabled()) {      // tiempo de GPU de la pasada (consultas sin esperar; se lee la del cuadro anterior): fase 13 del registro
		if (!sfFx.qa) { pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfFx.qa); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfFx.qb); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &sfFx.qf); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &sfFx.qd); }
		if (sfFx.qpending && sfFx.qa && sfFx.qb && sfFx.qf && sfFx.qd) { UINT64 a = 0, b = 0, hz = 0; BOOL dj = TRUE;
			if (sfFx.qd->GetData(&dj, sizeof(dj), 0) == S_OK && sfFx.qf->GetData(&hz, sizeof(hz), 0) == S_OK && sfFx.qb->GetData(&b, sizeof(b), 0) == S_OK && sfFx.qa->GetData(&a, sizeof(a), 0) == S_OK) {
				if (!dj && hz && b >= a) Sf2hdPerfMark(13, double(b - a) * 1000.0 / double(hz)); sfFx.qpending = false; } } }
	bool timing = Sf2hdPerfEnabled() && sfFx.qa && !sfFx.qpending;
	IDirect3DSurface9 *sA0 = NULL, *sA1 = NULL, *sOut = NULL; sfFx.acc[0]->GetSurfaceLevel(0, &sA0); sfFx.acc[1]->GetSurfaceLevel(0, &sA1); sfFx.rt->GetSurfaceLevel(0, &sOut);
	if (timing) { sfFx.qd->Issue(D3DISSUE_BEGIN); sfFx.qa->Issue(D3DISSUE_END); }
	for (int i = 0; i < 16; ++i) pD3DDevice->SetTexture(i, NULL);
	pD3DDevice->SetTexture(5, aux);      // v25h: silueta de cada luchador (alfa = material) para las estelas que pasan por detras
	pD3DDevice->SetSamplerState(5, D3DSAMP_MINFILTER, D3DTEXF_POINT); pD3DDevice->SetSamplerState(5, D3DSAMP_MAGFILTER, D3DTEXF_POINT); pD3DDevice->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_NONE); pD3DDevice->SetSamplerState(5, D3DSAMP_SRGBTEXTURE, FALSE);
	pD3DDevice->SetSamplerState(5, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(5, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
	D3DVIEWPORT9 vp = { 0, 0, 1536, 896, 0.0f, 1.0f };
	pD3DDevice->BeginScene();
	pD3DDevice->SetVertexDeclaration(sfFx.decl); pD3DDevice->SetVertexShader(sfFx.vs);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE); pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
	const float* vb = sfFxVerts.empty() ? NULL : sfFxVerts.data(); const WORD* ib = sfFxIdx.empty() ? NULL : sfFxIdx.data();
	auto batch = [&](int first, int n, IDirect3DPixelShader9* ps) { if (n <= 0) return; pD3DDevice->SetPixelShader(ps);
		pD3DDevice->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, UINT(n) * 4, UINT(n) * 2, ib, D3DFMT_INDEX16, vb + size_t(first) * 64, 64); };
	pD3DDevice->SetRenderTarget(0, sA0); pD3DDevice->SetViewport(&vp); pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
	pD3DDevice->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf); batch(0, cnt[0], sfFx.ps);                                       // 1) emision + opacidad
	pD3DDevice->SetRenderTarget(0, sA1); pD3DDevice->SetViewport(&vp); pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
	pD3DDevice->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE); batch(cnt[0], cnt[1], sfFx.ps);      // 2) reflejadas (rgb)
	pD3DDevice->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA); batch(cnt[0] + cnt[1], cnt[2], sfFx.psB);      //    centros blancos (alfa)
	pD3DDevice->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf); pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	// 3) composicion
	IDirect3DTexture9* tex[5] = { lit, sfFx.acc[0], sfFx.acc[1], mode ? rows : NULL, mode ? map : NULL };
	for (int i = 0; i < 5; ++i) { DWORD f = i == 4 ? D3DTEXF_LINEAR : D3DTEXF_POINT; pD3DDevice->SetTexture(i, tex[i]);
		pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, f); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, f); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE); }
	float c[6][4] = { { floorY, float(mode), 1.0f, float(g->fx_ndips < 4 ? g->fx_ndips : 4) }, { mapW, mapH, mapZ, 0.0f } };
	for (int k = 0; k < 4; ++k) { float rad = g->fx_dips[k][3] > 1.0f ? g->fx_dips[k][3] : 1.0f; c[2 + k][0] = g->fx_dips[k][0]; c[2 + k][1] = g->fx_dips[k][1]; c[2 + k][2] = k < g->fx_ndips ? g->fx_dips[k][2] : 0.0f; c[2 + k][3] = 1.0f / (rad * rad); }
	pD3DDevice->SetPixelShaderConstantF(0, &c[0][0], 6);
	const float full[4 * 16] = { -1, 1, 0.5f, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,   1, 1, 0.5f, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,   -1, -1, 0.5f, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,   1, -1, 0.5f, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	// v30f: la composicion solo cambia pixeles donde hay particulas o bajadas: se copia ese trozo del cuadro iluminado y se compone encima de el mismo, en su caja. Si ocupa mas de medio cuadro, como antes.
	bool dentro = false; IDirect3DSurface9* sLit = NULL;
	if (sfLigera) { RECT caja = SfFilas(0); float x0 = 1536, y0 = 896, x1 = 0, y1 = 0; auto crece = [&](float a, float b, float d, float e) { x0 = min(x0, a); y0 = min(y0, b); x1 = max(x1, d); y1 = max(y1, e); };
		for (int i = 0; i < total; ++i) { const float* v = vb + size_t(i) * 64; const float ex = i >= cnt[0] && i < cnt[0] + cnt[1] ? 9.0f : 0.0f; crece((v[0] + 1) * 768, (1 - v[1]) * 448 - ex, (v[48] + 1) * 768, (1 - v[49]) * 448 + ex); }      // las reflejadas se leen movidas unos px por las ondas
		for (int k = 0; k < g->fx_ndips && k < 4; ++k) { const float R = 2.5f * max(1.0f, g->fx_dips[k][3]); crece(g->fx_dips[k][0] - R, g->fx_dips[k][1] - R, g->fx_dips[k][0] + R, g->fx_dips[k][1] + R); }
		RECT q = { max(0L, LONG(floorf(x0))), max(caja.top, LONG(floorf(y0))), min(1536L, LONG(ceilf(x1))), min(caja.bottom, LONG(ceilf(y1))) }; if (q.left >= q.right || q.top >= q.bottom) { q.left = 0; q.right = 1; q.top = caja.top; q.bottom = q.top + 1; }
		if ((q.right - q.left) * (q.bottom - q.top) < 1536 * (caja.bottom - caja.top) * 6 / 10 && SUCCEEDED(lit->GetSurfaceLevel(0, &sLit)) && SUCCEEDED(pD3DDevice->StretchRect(sLit, &q, sOut, &q, D3DTEXF_NONE))) { caja = q; dentro = true; pD3DDevice->SetTexture(0, sfFx.rt); }
		pD3DDevice->SetRenderTarget(0, dentro ? sLit : sOut); SfTijera(caja); }
	else pD3DDevice->SetRenderTarget(0, sOut);
	pD3DDevice->SetViewport(&vp); pD3DDevice->SetPixelShader(sfFx.psComp);
	pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, full, 64); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->EndScene();
	if (timing) { sfFx.qb->Issue(D3DISSUE_END); sfFx.qf->Issue(D3DISSUE_END); sfFx.qd->Issue(D3DISSUE_END); sfFx.qpending = true; }
	for (int i = 0; i < 6; ++i) pD3DDevice->SetTexture(i, NULL);
	if (sA0) sA0->Release(); if (sA1) sA1->Release(); if (sOut) sOut->Release(); if (sLit) sLit->Release();
	sfFx.out = dentro ? NULL : sfFx.rt;
}
// volcado de diagnostico: superficie del cuadro que se presenta (con particulas si las hubo)
static IDirect3DSurface9* SfFxDumpSurface(IDirect3DSurface9* def) { if (!sfFx.out) { def->AddRef(); return def; } IDirect3DSurface9* s = NULL; sfFx.out->GetSurfaceLevel(0, &s); return s; }

// v24f: se inicializan todos los paquetes (Guile y Bison); listo si todos cargan. v25e: en funcion aparte, con avance opcional
// (step = pasos hechos / total) para la pantalla de carga, que la llama antes del primer cuadro; si no, se llama en el primer cuadro.
static void SfLitInitAll(void (*step)(int done, int total))
{
	int n = Sf2hdLightPackCount(); bool all = n > 0, lig = n > 0; sfLigera = false; sfLit.tried = true; sfLitB.tried = true; sfLitB.pack = -1; sfLitC.tried = false;
	int total = 0, done = 0; bool anyC = false;
	for (int i = 0; i < n; ++i) { if (!Sf2hdLightPackDirAt(i)) continue; if (strcmp(Sf2hdLightPackKind(i), "fighters") == 0) { if (!anyC) { anyC = true; ++total; } } else ++total; }
	if (n > 0 && Sf2hdLightFxShader() && !sfFx.tried) ++total;
	if (step) step(0, total);
	for (int i = 0; i < n; ++i) { const char* dir = Sf2hdLightPackDirAt(i); if (!dir) continue;
		if (strcmp(Sf2hdLightPackKind(i), "fighters") == 0) { if (!sfLitC.tried) { sfLitC.tried = true; sfLitC.ok = SfLitCInit(dir); if (!sfLitC.ok) { SfLitCRelease(); sfLitC.tried = true; all = false; } lig = lig && sfLigC; if (step) step(++done, total); } }
		else if (strcmp(Sf2hdLightPackKind(i), "bison") == 0) { sfLitB.ok = SfLitBInit(dir); sfLitB.pack = i; if (!sfLitB.ok) { SfLitBRelease(); sfLitB.tried = true; all = false; } lig = lig && sfLigB; if (step) step(++done, total); }
		else { sfLit.ok = SfLitInit(dir); if (!sfLit.ok) { SfLitRelease(); sfLit.tried = true; all = false; } lig = lig && sfLigA; if (step) step(++done, total); } }
	// v24v: las particulas se preparan aqui (sombreadores y destinos), no en el primer golpe, para que no haya un tiron en la pelea
	if (n > 0 && Sf2hdLightFxShader() && !sfFx.tried) { sfFx.tried = true; sfFx.ok = SfFxInit(); if (!sfFx.ok) { SfFxRelease(); sfFx.tried = true; } if (step) step(++done, total); }
	sfLigera = all && lig; if (n > 0) SfLitLog(sfLigera ? "luz ligera" : "luz como antes de la v30f (hay un luz.hlsl sin la marca SF2HD_LUZ_LIGERA)");
	if (all && n > 0) Sf2hdSetLightGpuReady(1);
}

// Compone el cuadro iluminado en sfLit.rt. true = el cuadro HD a mostrar esta en sfLit.rt.
static bool SfLitPresent(const unsigned int* frame, int w, int h)
{
	if (!sfLit.tried) SfLitInitAll(NULL);
	const Sf2hdGpuLight* g = Sf2hdGetLight();
	if (g && sfLitB.ok && g->pack == sfLitB.pack && w == 1536 && h == 896) { if (SfLitPresentB(frame, g)) { sf2hdPresentTexture = sfFx.out ? sfFx.out : sfLitB.rt; return true; } return false; }
	if (g && w == 1536 && h == 896 && strcmp(Sf2hdLightPackKind(g->pack), "fighters") == 0) { if (sfLitC.ok && SfLitPresentC(frame, g)) { sf2hdPresentTexture = sfFx.out ? sfFx.out : sfLitC.rt; return true; } return false; }      // v24i
	if (!g || !sfLit.ok || (sfLitB.pack >= 0 && g->pack == sfLitB.pack) || w != 1536 || h != 896) return false;
	double perfUpload = Sf2hdPerfNow();
	IDirect3DTexture9 *fgTex = sfCardFg ? sfCardFg : sfLit.fg, *auxTex = sfCardFg ? sfCardAux : sfLit.aux;      // v25y FASE 5
	if (!sfCardFg) { SfLitUpload(sfLit.fg, frame, w, h); SfLitUpload(sfLit.aux, g->aux, w, h); }
	{ D3DLOCKED_RECT lr; if (SUCCEEDED(sfLit.rows->LockRect(0, &lr, NULL, D3DLOCK_DISCARD))) { SfLucesEnFilas(lr.pBits, g, &g->lcol[0][0], sfLigA); sfLit.rows->UnlockRect(0); } }
	Sf2hdPerfMark(5, Sf2hdPerfNow() - perfUpload);
	// tiempo de GPU de la pasada de luz (consultas sin esperar; se lee la del cuadro anterior)
	if (Sf2hdPerfEnabled()) {
		if (!sfLit.qa) { pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfLit.qa); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &sfLit.qb); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &sfLit.qf); pD3DDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &sfLit.qd); }
		if (sfLit.qpending && sfLit.qa && sfLit.qb && sfLit.qf && sfLit.qd) { UINT64 a = 0, b = 0, hz = 0; BOOL dj = TRUE;
			if (sfLit.qd->GetData(&dj, sizeof(dj), 0) == S_OK && sfLit.qf->GetData(&hz, sizeof(hz), 0) == S_OK && sfLit.qb->GetData(&b, sizeof(b), 0) == S_OK && sfLit.qa->GetData(&a, sizeof(a), 0) == S_OK) {
				if (!dj && hz && b >= a) Sf2hdPerfMark(12, double(b - a) * 1000.0 / double(hz)); sfLit.qpending = false; } }
	}
	bool timing = Sf2hdPerfEnabled() && sfLit.qa && !sfLit.qpending;
	sfLit.saved->Capture();
	IDirect3DSurface9 *back = NULL, *target = NULL, *sun = NULL, *sGl = NULL, *sBh = NULL, *sBv = NULL;
	pD3DDevice->GetRenderTarget(0, &back);
	sfLit.rt->GetSurfaceLevel(0, &target); sfLit.sunvis->GetSurfaceLevel(0, &sun);
	sfLit.glint->GetSurfaceLevel(0, &sGl); if (!sfLitQ.on) { sfLit.blurh->GetSurfaceLevel(0, &sBh); sfLit.blurv->GetSurfaceLevel(0, &sBv); }
	if (!sfLitZeroA) { IDirect3DSurface9* z[2] = { sBh, sBv }; SfLitZero(z, 2);
		for (int k = 0; k < 3; ++k) { IDirect3DSurface9* q = NULL; if (sfLitQ.on) sfLitQ.t[k]->GetSurfaceLevel(0, &q); SfLitZero(&q, 1); if (q) q->Release(); } sfLitZeroA = true; }
	if (timing) { sfLit.qd->Issue(D3DISSUE_BEGIN); sfLit.qa->Issue(D3DISSUE_END); }
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	IDirect3DTexture9* tex[14] = { fgTex, auxTex, sfLit.rows, sfLit.layer[0], sfLit.layer[1], sfLit.layer[2], sfLit.layer[3], sfLit.layer[4], sfLit.layer[5], sfLit.layer[6], sfLit.layer[7], sfLit.layer[8], sfLit.layer[9], sfLit.sunvis };
	for (int i = 0; i < 14; ++i) {
		pD3DDevice->SetTexture(i, i == 13 ? NULL : tex[i]);
		DWORD filter = (i <= 2 || i == 13) ? D3DTEXF_POINT : D3DTEXF_LINEAR;
		pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, filter); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, filter); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
		pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
	}
	pD3DDevice->SetPixelShaderConstantF(0, &g->c[0][0], 10);
	pD3DDevice->SetPixelShaderConstantF(10, &g->lights[0][0], 16);
	pD3DDevice->SetPixelShaderConstantF(26, &g->top[0][0], 3);      // v24g: luz superior de los luchadores
	pD3DDevice->SetPixelShaderConstantF(70, &g->lcol[0][0], 16);      // v24t: color de cada poder
	pD3DDevice->SetVertexDeclaration(sfLit.decl); pD3DDevice->SetVertexShader(sfLit.vs);
	const float quad[16] = { -1, 1, 0.5f, 1, 1, 1, 0.5f, 1, -1, -1, 0.5f, 1, 1, -1, 0.5f, 1 };
	pD3DDevice->BeginScene();
	// 1) visibilidad del sol (1x1)
	D3DVIEWPORT9 vp1 = { 0, 0, 1, 1, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, sun); pD3DDevice->SetViewport(&vp1);
	pD3DDevice->SetPixelShader(sfLit.psSun); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16);
	// 1b) resplandor de los destellos del avion: nucleo 1536x896 -> desenfoque horizontal 768x896 -> vertical 768x448
	for (int i = 14; i < 16; ++i) { pD3DDevice->SetSamplerState(i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE); }
	pD3DDevice->SetTexture(14, NULL); pD3DDevice->SetTexture(15, NULL);
	D3DVIEWPORT9 vpg = { 0, 0, 1536, 896, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, sGl); pD3DDevice->SetViewport(&vpg);
	pD3DDevice->SetPixelShader(sfLit.psGlint); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16);
	if (sfLitQ.on) for (int k = 0; k < 3; ++k) {      // v26e
		IDirect3DSurface9* q = NULL; sfLitQ.t[k]->GetSurfaceLevel(0, &q); D3DVIEWPORT9 v = { 0, 0, 384, 224, 0.0f, 1.0f }; pD3DDevice->SetTexture(15, NULL); pD3DDevice->SetRenderTarget(0, q); pD3DDevice->SetViewport(&v);
		pD3DDevice->SetTexture(15, k ? sfLitQ.t[k - 1] : sfLit.glint); pD3DDevice->SetPixelShader(sfLitQ.ps[k]); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16); if (q) q->Release(); }
	else {
	D3DVIEWPORT9 vph = { 0, 0, 768, 896, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, sBh); pD3DDevice->SetViewport(&vph);
	pD3DDevice->SetTexture(15, sfLit.glint); pD3DDevice->SetPixelShader(sfLit.psBlurH); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16);
	pD3DDevice->SetTexture(15, NULL);
	D3DVIEWPORT9 vpv = { 0, 0, 768, 448, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, sBv); pD3DDevice->SetViewport(&vpv);
	pD3DDevice->SetTexture(15, sfLit.blurh); pD3DDevice->SetPixelShader(sfLit.psBlurV); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16); }
	pD3DDevice->SetTexture(15, NULL);
	// 2) cuadro iluminado 1536x896
	D3DVIEWPORT9 vp2 = { 0, 0, 1536, 896, 0.0f, 1.0f }; pD3DDevice->SetRenderTarget(0, target); pD3DDevice->SetViewport(&vp2);
	pD3DDevice->SetTexture(13, sfLit.sunvis); pD3DDevice->SetTexture(14, sfLitQ.on ? sfLitQ.t[2] : sfLit.blurv);
	if (sfLigera) SfTijera(SfFilas(0));      // v30f
	pD3DDevice->SetPixelShader(sfLit.ps); pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, 16); pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->EndScene();
	if (timing) { sfLit.qb->Issue(D3DISSUE_END); sfLit.qf->Issue(D3DISSUE_END); sfLit.qd->Issue(D3DISSUE_END); sfLit.qpending = true; }
	SfFxPass(sfLit.rt, g, auxTex, NULL, NULL, 0.0f, 0.0f, 0.0f, 0.0f);      // v24v: particulas de impacto (sin piso mojado)
	pD3DDevice->SetRenderTarget(0, back);
	for (int i = 0; i < 16; ++i) pD3DDevice->SetTexture(i, NULL);
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL);
	sfLit.saved->Apply();
	// evidencia optativa: el cuadro iluminado tal cual (1536x896), antes de escalarlo a la ventana
	if (Sf2hdWantsLitDump()) {
		if (!sfLit.dumpSurface) pD3DDevice->CreateOffscreenPlainSurface(2048, 1024, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sfLit.dumpSurface, NULL);
		D3DLOCKED_RECT lr;
		IDirect3DSurface9* ds = SfFxDumpSurface(target);
		if (sfLit.dumpSurface && ds && SUCCEEDED(pD3DDevice->GetRenderTargetData(ds, sfLit.dumpSurface)) && SUCCEEDED(sfLit.dumpSurface->LockRect(&lr, NULL, D3DLOCK_READONLY))) {
			Sf2hdLitDump(lr.pBits, 1536, 896, lr.Pitch); sfLit.dumpSurface->UnlockRect(); }
		if (ds) ds->Release();
	}
	if (back) back->Release(); if (target) target->Release(); if (sun) sun->Release(); if (sGl) sGl->Release(); if (sBh) sBh->Release(); if (sBv) sBv->Release();
	sf2hdPresentTexture = sfFx.out ? sfFx.out : sfLit.rt;      // v24v
	return true;
}

// ---- v24c: menu de opciones HD (Alt+F12), dibujado encima de todo (HD u original). Solo presentacion.
extern int Sf2hdMenuState(int*, int*, int*, int*, int*);
static ID3DXFont* sfMenuFont = NULL; static ID3DXFont* sfMenuFontSmall = NULL; static int sfMenuFontH = 0;
static IDirect3DStateBlock9* sfMenuState = NULL;
static void SfMenuRelease() { RELEASE(sfMenuFont) RELEASE(sfMenuFontSmall) RELEASE(sfMenuState) sfMenuFontH = 0; }
static void SfMenuRect(float x0, float y0, float x1, float y1, D3DCOLOR c)
{
	struct V { float x, y, z, rhw; D3DCOLOR c; } v[4] = { { x0, y0, 0, 1, c }, { x1, y0, 0, 1, c }, { x0, y1, 0, 1, c }, { x1, y1, 0, 1, c } };
	pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V));
}
static void SfMenuDraw()
{
	int sel, actors, stage, light, avail;
	if (!Sf2hdMenuState(&sel, &actors, &stage, &light, &avail)) return;
	RECT box; GetClientRect(hVidWnd, &box); int w = box.right - box.left, h = box.bottom - box.top; if (w <= 0 || h <= 0) return;
	int fh = h / 22 < 18 ? 18 : h / 22;
	if (!sfMenuFont || sfMenuFontH != fh) {
		RELEASE(sfMenuFont) RELEASE(sfMenuFontSmall)
		if (FAILED(D3DXCreateFontW(pD3DDevice, fh, 0, FW_BOLD, 1, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(L"Arial"), &sfMenuFont))) { sfMenuFont = NULL; return; }
		D3DXCreateFontW(pD3DDevice, fh * 2 / 3, 0, FW_NORMAL, 1, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(L"Arial"), &sfMenuFontSmall);
		sfMenuFontH = fh;
	}
	if (!sfMenuState && FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfMenuState))) { sfMenuState = NULL; return; }
	sfMenuState->Capture();
	pD3DDevice->SetTexture(0, NULL); pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL);
	pD3DDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
	pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	pD3DDevice->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); pD3DDevice->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
	pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
	float pw = float(fh) * 20.0f, ph = float(fh) * 8.4f; if (pw > w * 0.92f) pw = w * 0.92f;
	float px = (w - pw) * 0.5f, py = (h - ph) * 0.5f, b = fh < 30 ? 2.0f : 3.0f;
	const D3DCOLOR gold = D3DCOLOR_ARGB(255, 255, 196, 40), white = D3DCOLOR_ARGB(255, 240, 240, 240), dim = D3DCOLOR_ARGB(255, 140, 140, 150);
	SfMenuRect(px, py, px + pw, py + ph, D3DCOLOR_ARGB(225, 10, 14, 38));
	SfMenuRect(px, py, px + pw, py + b, gold); SfMenuRect(px, py + ph - b, px + pw, py + ph, gold);
	SfMenuRect(px, py, px + b, py + ph, gold); SfMenuRect(px + pw - b, py, px + pw, py + ph, gold);
	float lh = float(fh) * 1.35f, ly = py + fh * 0.55f;
	RECT r = { LONG(px), LONG(ly), LONG(px + pw), LONG(ly + lh) };
	sfMenuFont->DrawTextW(NULL, SfT(SFT_MENU_TITULO), -1, &r, DT_CENTER | DT_NOCLIP, gold);
	ly += lh * 1.35f;
	SfMenuRect(px + fh, ly - lh * 0.25f, px + pw - fh, ly - lh * 0.25f + 1.0f, D3DCOLOR_ARGB(160, 255, 196, 40));
	const wchar_t* label[3] = { SfT(SFT_MENU_PERSONAJES), SfT(SFT_MENU_FONDOS), SfT(SFT_MENU_LUZ) };
	const wchar_t* value[3] = { actors ? L"HD" : SfT(SFT_MENU_ORIGINALES), stage ? L"HD" : SfT(SFT_MENU_ORIGINALES), SfT(light == 2 ? SFT_MENU_ALTA : light ? SFT_MENU_MEDIA : SFT_MENU_APAGADA) };
	for (int i = 0; i < 3; ++i) {
		bool off = i == 2 && (!avail || !stage);
		D3DCOLOR c = i == sel ? gold : (off ? dim : white);
		if (i == sel) SfMenuRect(px + fh * 0.6f, ly - fh * 0.1f, px + pw - fh * 0.6f, ly + fh * 1.15f, D3DCOLOR_ARGB(70, 255, 196, 40));
		RECT a = { LONG(px + fh * 1.2f), LONG(ly), LONG(px + pw - fh * 1.2f), LONG(ly + lh) };
		sfMenuFont->DrawTextW(NULL, i == sel ? L"\x25ba" : L"", -1, &a, DT_LEFT | DT_NOCLIP, c);
		a.left += LONG(fh * 1.4f);
		sfMenuFont->DrawTextW(NULL, label[i], -1, &a, DT_LEFT | DT_NOCLIP, c);
		sfMenuFont->DrawTextW(NULL, value[i], -1, &a, DT_RIGHT | DT_NOCLIP, c);
		ly += lh;
	}
	if (sfMenuFontSmall) {
		RECT n = { LONG(px), LONG(ly + fh * 0.15f), LONG(px + pw), LONG(ly + fh * 1.2f) };
		if (!stage && light) sfMenuFontSmall->DrawTextW(NULL, SfT(SFT_MENU_FALTA_FONDOS), -1, &n, DT_CENTER | DT_NOCLIP, dim);
		else if (!avail) sfMenuFontSmall->DrawTextW(NULL, SfT(SFT_MENU_SIN_LUZ), -1, &n, DT_CENTER | DT_NOCLIP, dim);
		RECT k = { LONG(px), LONG(py + ph - fh * 1.25f), LONG(px + pw), LONG(py + ph - fh * 0.2f) };
		sfMenuFontSmall->DrawTextW(NULL, SfT(SFT_MENU_TECLAS), -1, &k, DT_CENTER | DT_NOCLIP, white);
	}
	sfMenuState->Apply();
}

// ---- v25e: PANTALLA DE CARGA INICIAL (solo presentacion). La pide sf2hd_fbneo.cpp (Initialise) mientras se carga el arte HD; el
// emulador esta detenido en su primer cuadro, como siempre. Se dibuja y presenta en el hilo del emulador fuera de BeginScene/EndScene
// de un cuadro, con su propio bloque de estado. Mismo aspecto que el lanzador (SF2HD.exe): fondo de escenario, logo del juego,
// barra ambar. Al terminar la carga se sueltan sus recursos y no vuelve.
static bool sfAltActive = false;      // la salida activa es DirectX9 Alt y su dispositivo existe
struct SfLoadUi { bool tried, fontsAdded; IDirect3DTexture9 *bg, *logo; int bgW, bgH, logoW, logoH; ID3DXFont *fLabel, *fPct, *fTag; int fontH; IDirect3DStateBlock9* st; };
static SfLoadUi sfLoad = {};
static void SfLoadRelease() { RELEASE(sfLoad.bg) RELEASE(sfLoad.logo) RELEASE(sfLoad.fLabel) RELEASE(sfLoad.fPct) RELEASE(sfLoad.fTag) RELEASE(sfLoad.st) sfLoad.fontH = 0; sfLoad.tried = false; }
static IDirect3DTexture9* SfLoadImage(const char* path, int* w, int* h)
{
	int comp = 0; int iw = 0, ih = 0; if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return NULL;
	if (!stbi_info(path, &iw, &ih, &comp) || iw <= 0 || ih <= 0) return NULL;
	IDirect3DTexture9* t = SfLitLoadPng(path); if (t) { *w = iw; *h = ih; } return t;
}
struct SfLoadV { float x, y, z, rhw; D3DCOLOR c; float u, v; };
static void SfLoadQuad(IDirect3DTexture9* tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, D3DCOLOR tl, D3DCOLOR tr, D3DCOLOR bl, D3DCOLOR br)
{
	SfLoadV q[4] = { { x0 - 0.5f, y0 - 0.5f, 0, 1, tl, u0, v0 }, { x1 - 0.5f, y0 - 0.5f, 0, 1, tr, u1, v0 }, { x0 - 0.5f, y1 - 0.5f, 0, 1, bl, u0, v1 }, { x1 - 0.5f, y1 - 0.5f, 0, 1, br, u1, v1 } };
	pD3DDevice->SetTexture(0, tex);
	pD3DDevice->SetTextureStageState(0, D3DTSS_COLOROP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2); pD3DDevice->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE); pD3DDevice->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAOP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2); pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE); pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(SfLoadV));
}
int Sf2hdLoadingAvailable() { return sfAltActive && pD3DDevice && pD3DDevice->TestCooperativeLevel() == D3D_OK ? 1 : 0; }
int Sf2hdLoadingFrame(float progress, const wchar_t* label, const wchar_t* tag, const char* background)
{
	if (!Sf2hdLoadingAvailable()) return 0;
	RECT box; GetClientRect(hVidWnd, &box); int W = box.right - box.left, H = box.bottom - box.top; if (W <= 0 || H <= 0) return 0;
	if (!sfLoad.tried) {
		sfLoad.tried = true;
		if (!sfLoad.fontsAdded) { sfLoad.fontsAdded = true;      // tipografia del lanzador (OFL), privada de este proceso
			AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-SemiBold.ttf", FR_PRIVATE, 0);
			AddFontResourceExA("sf2hd/lanzador/fuentes/BarlowCondensed-ExtraBoldItalic.ttf", FR_PRIVATE, 0); }
		sfLoad.bg = SfLoadImage(background ? background : "sf2hd/lanzador/fondo-carga.jpg", &sfLoad.bgW, &sfLoad.bgH);
		sfLoad.logo = SfLoadImage("sf2hd/lanzador/logo.png", &sfLoad.logoW, &sfLoad.logoH);
		if (FAILED(pD3DDevice->CreateStateBlock(D3DSBT_ALL, &sfLoad.st))) sfLoad.st = NULL;
	}
	if (!sfLoad.st) return 0;
	int fh = H / 30 < 16 ? 16 : H / 30;
	if (sfLoad.fontH != fh) {
		RELEASE(sfLoad.fLabel) RELEASE(sfLoad.fPct) RELEASE(sfLoad.fTag)
		D3DXCreateFontW(pD3DDevice, fh, 0, FW_SEMIBOLD, 1, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(L"Barlow Condensed SemiBold"), &sfLoad.fLabel);
		D3DXCreateFontW(pD3DDevice, fh * 3 / 2, 0, FW_EXTRABOLD, 1, TRUE, DEFAULT_CHARSET, OUT_TT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(L"Barlow Condensed ExtraBold"), &sfLoad.fPct);
		D3DXCreateFontW(pD3DDevice, fh * 4 / 5, 0, FW_SEMIBOLD, 1, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, SfFuente(L"Barlow Condensed SemiBold"), &sfLoad.fTag);
		sfLoad.fontH = fh;
	}
	if (progress < 0) progress = 0; if (progress > 1) progress = 1;
	sfLoad.st->Capture();
	pD3DDevice->SetPixelShader(NULL); pD3DDevice->SetVertexShader(NULL); pD3DDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
	pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE); pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE); pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
	pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); pD3DDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
	pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(6, 8, 14), 0.0f, 0);
	pD3DDevice->BeginScene();
	const D3DCOLOR white = D3DCOLOR_ARGB(255, 255, 255, 255);
	if (sfLoad.bg) {      // fondo a sangre (recorte centrado), oscurecido hacia abajo
		float s = max(float(W) / sfLoad.bgW, float(H) / sfLoad.bgH), uw = W / (s * sfLoad.bgW), vh = H / (s * sfLoad.bgH);
		SfLoadQuad(sfLoad.bg, 0, 0, float(W), float(H), 0.5f - uw / 2, 0.5f - vh / 2, 0.5f + uw / 2, 0.5f + vh / 2, white, white, white, white);
	}
	const D3DCOLOR shadeTop = D3DCOLOR_ARGB(120, 6, 8, 14), shadeMid = D3DCOLOR_ARGB(190, 6, 8, 14), shadeBot = D3DCOLOR_ARGB(245, 6, 8, 14);
	SfLoadQuad(NULL, 0, 0, float(W), H * 0.60f, 0, 0, 0, 0, shadeTop, shadeTop, shadeMid, shadeMid);
	SfLoadQuad(NULL, 0, H * 0.60f, float(W), float(H), 0, 0, 0, 0, shadeMid, shadeMid, shadeBot, shadeBot);
	float vw = min(float(W), H * 16.0f / 9.0f), cx = W * 0.5f;      // zona util 16:9 centrada
	if (sfLoad.logo) { float lw = vw * 0.42f, lh = lw * sfLoad.logoH / sfLoad.logoW; SfLoadQuad(sfLoad.logo, cx - lw / 2, H * 0.17f, cx + lw / 2, H * 0.17f + lh, 0, 0, 1, 1, white, white, white, white); }
	float bx0 = cx - vw * 0.30f, bx1 = cx + vw * 0.30f, by = H * 0.80f, bh = H * 0.006f < 3 ? 3.0f : H * 0.006f;
	SfLoadQuad(NULL, bx0, by, bx1, by + bh, 0, 0, 0, 0, D3DCOLOR_ARGB(46, 255, 255, 255), D3DCOLOR_ARGB(46, 255, 255, 255), D3DCOLOR_ARGB(46, 255, 255, 255), D3DCOLOR_ARGB(46, 255, 255, 255));
	float fx = bx0 + (bx1 - bx0) * progress;
	if (fx > bx0 + 0.5f) {
		const D3DCOLOR a0 = D3DCOLOR_ARGB(255, 214, 120, 28), a1 = D3DCOLOR_ARGB(255, 255, 206, 110);
		SfLoadQuad(NULL, bx0, by, fx, by + bh, 0, 0, 0, 0, a0, a1, a0, a1);
		float gw = bh * 14; const D3DCOLOR g0 = D3DCOLOR_ARGB(0, 255, 240, 200), g1 = D3DCOLOR_ARGB(178, 255, 240, 200);      // punta mas clara
		SfLoadQuad(NULL, max(bx0, fx - gw), by, fx, by + bh, 0, 0, 0, 0, g0, g1, g0, g1);
	}
	if (sfLoad.fLabel && label) { RECT r = { LONG(bx0), LONG(by - fh * 1.7f), LONG(bx1), LONG(by - fh * 0.35f) };
		sfLoad.fLabel->DrawTextW(NULL, label, -1, &r, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOCLIP, D3DCOLOR_ARGB(225, 236, 231, 220)); }
	if (sfLoad.fPct) { wchar_t pct[16]; _snwprintf(pct, 15, L"%d%%", int(progress * 100.0f + 0.0001f)); pct[15] = 0;
		RECT r = { LONG(bx0), LONG(by - fh * 2.0f), LONG(bx1), LONG(by - fh * 0.25f) };
		sfLoad.fPct->DrawTextW(NULL, pct, -1, &r, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOCLIP, D3DCOLOR_ARGB(255, 255, 206, 110)); }
	if (sfLoad.fTag && tag) {      // marca del modo debug: etiqueta ambar arriba a la derecha
		RECT m = { 0, 0, 0, 0 }; sfLoad.fTag->DrawTextW(NULL, tag, -1, &m, DT_CALCRECT | DT_SINGLELINE, 0);
		float pad = fh * 0.6f, tw = float(m.right - m.left), th = float(m.bottom - m.top), x1 = cx + vw * 0.5f - fh * 1.2f, y0 = fh * 1.2f;
		SfLoadQuad(NULL, x1 - tw - pad * 2, y0, x1, y0 + th + pad, 0, 0, 0, 0, D3DCOLOR_ARGB(235, 255, 190, 60), D3DCOLOR_ARGB(235, 255, 190, 60), D3DCOLOR_ARGB(235, 236, 160, 40), D3DCOLOR_ARGB(235, 236, 160, 40));
		RECT r = { LONG(x1 - tw - pad), LONG(y0 + pad * 0.5f), LONG(x1 - pad), LONG(y0 + pad * 0.5f + th) };
		sfLoad.fTag->DrawTextW(NULL, tag, -1, &r, DT_LEFT | DT_SINGLELINE | DT_NOCLIP, D3DCOLOR_ARGB(255, 20, 14, 6)); }
	pD3DDevice->EndScene();
	sfLoad.st->Apply();
	if (const char* dd = getenv("SF2HD_LOADING_DUMP")) {      // v25e, solo pruebas: cada cuadro de la pantalla de carga (.bgra) y su avance
		static int nShot = 0; static LARGE_INTEGER t0 = {}; LARGE_INTEGER now, fq; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&fq); if (!t0.QuadPart) t0 = now;
		char name[600]; _snprintf(name, 599, "%s/carga.txt", dd); name[599] = 0;
		if (FILE* f = fopen(name, "a")) { _locale_t l = _create_locale(LC_NUMERIC, "C"); _fprintf_l(f, "%d %.1f %.4f %S\n", l, nShot, double(now.QuadPart - t0.QuadPart) * 1000.0 / double(fq.QuadPart), progress, label ? label : L""); _free_locale(l); fclose(f); }
		IDirect3DSurface9 *gpu = NULL, *cpu = NULL; D3DSURFACE_DESC d;
		if (SUCCEEDED(pD3DDevice->GetRenderTarget(0, &gpu))) { gpu->GetDesc(&d);
			if (SUCCEEDED(pD3DDevice->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &cpu, NULL)) && SUCCEEDED(pD3DDevice->GetRenderTargetData(gpu, cpu))) {
				D3DLOCKED_RECT lr; if (SUCCEEDED(cpu->LockRect(&lr, NULL, D3DLOCK_READONLY))) { _snprintf(name, 599, "%s/carga-%03d.bgra", dd, nShot);
					if (FILE* f = fopen(name, "wb")) { unsigned wh[2] = { d.Width, d.Height }; fwrite(wh, 4, 2, f); for (UINT y = 0; y < d.Height; ++y) fwrite((char*)lr.pBits + y * lr.Pitch, 4, d.Width, f); fclose(f); }
					cpu->UnlockRect(); } }
			if (cpu) cpu->Release(); gpu->Release(); }
		++nShot;
	}
	pD3DDevice->Present(NULL, NULL, NULL, NULL);
	return 1;
}
void Sf2hdLoadingGpu(void (*step)(int done, int total)) { if (Sf2hdLoadingAvailable() && !sfLit.tried) SfLitInitAll(step); }
void Sf2hdLoadingEnd() { SfLoadRelease(); }

#include "../../../sf2hd/sf2hd_versus_draw.h"		// SF2HD: VERSUS LOCAL
#include "../../../sf2hd/sf2hd_lua_draw.h"		// SF2HD: guiones de Lua (modo entrenamiento) a la resolucion de la ventana
#include "../../../sf2hd/sf2hd_cine_draw.h"		// SF2HD v27: escenas a pantalla completa (VS)
#include "../../../sf2hd/sf2hd_training_legend.h"		// SF2HD: ENTRENAMIENTO, leyenda de como se sale
#include "../../../sf2hd/sf2hd_store_gpu.h"		// SF2HD v25y FASE 3: almacen de texturas en la tarjeta
#include "../../../sf2hd/sf2hd_paint_gpu.h"		// SF2HD v25y FASE 4: pintor de la tarjeta
#include "../../../sf2hd/sf2hd_globo_draw.h"		// SF2HD v27: el mapa de la seleccion, en globo 3D

static void dx9AltReleaseTexture()
{
	SfPaintRelease();    // v25y FASE 4
	SfStoreRelease();    // v25y FASE 3
	SfVsRelease();       // VERSUS LOCAL
	SfTrainingLegendRelease();
	SfCineRelease();     // v27
	SfTrainingRelease(); // tarjeta del modo entrenamiento
	SfLuaRelease();      // guiones de Lua en HD
	SfGloboRelease();    // v27
	SfSelRelease();      // v30: seleccion con los bustos de VERSUS
	SfLoadRelease();     // v25e
	SfMenuRelease();     // v24c
	SfLitRelease();      // v24 LUZ
	SfLitBRelease();     // v24f
	SfLitCRelease();     // v24i
	SfFxRelease();       // v24v
	sfVisY0 = 0.0f; sfVisY1 = 896.0f;      // v30f
	Sf2hdResetCamera();
	memset(sf2hdHudUploadedRows,0,sizeof(sf2hdHudUploadedRows));
	sf2hdHudUploaded.clear(); // invalidar tambien tras perdida/reset de dispositivo
	SfPerfGpuRelease();
	RELEASE(emuTexture)
	RELEASE(sf2hdTexture)
	RELEASE(sf2hdHudTexture)
}

// Returns true if the HD frame for the image currently in pVidImage was uploaded
static bool dx9AltSf2hdUpload(int* pnWidth, int* pnHeight)
{
	const unsigned int* pFrame = Sf2hdGetFrame(pnWidth, pnHeight);
	if (pFrame == NULL || nRotateGame || *pnWidth > SF2HD_TEXTURE_WIDTH || *pnHeight > SF2HD_TEXTURE_HEIGHT) {
		return false;
	}
	if (const int globo = SfGloboUpload(pFrame, *pnWidth, *pnHeight)) return globo > 0;      // v27: seleccion con el globo
	if (Sf2hdFrameOnGpu()) {      // v25y FASE 4: ya esta en la tarjeta (si se perdio con el dispositivo, este cuadro sale original)
		if (!sfPaint.ok) { sf2hdPresentTexture = NULL; return false; }
		sfCardFg = sfPaint.rt[0]; sfCardAux = sfPaint.aux; sfCardBehind = sfPaint.behind;      // FASE 5: con luz, el sombreador lee ahi mismo; aux y behind existen siempre que la lista los pidio
		const bool lit = (sfCardAux || !Sf2hdGetLight()) && SfLitPresent(pFrame, *pnWidth, *pnHeight); sfCardFg = sfCardAux = sfCardBehind = NULL;
		if (!lit) sf2hdPresentTexture = sfPaint.rt[0]; return true; }
	if (SfLitPresent(pFrame, *pnWidth, *pnHeight)) return true;      // v24 LUZ (v24f: SfLitPresent elige sfLit.rt o sfLitB.rt)
	sf2hdPresentTexture = NULL;
	if (sf2hdTexture == NULL) {
		if (FAILED(pD3DDevice->CreateTexture(SF2HD_TEXTURE_WIDTH, SF2HD_TEXTURE_HEIGHT, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &sf2hdTexture, NULL))) {
			sf2hdTexture = NULL;
			return false;
		}
	}
	double perfUpload=Sf2hdPerfNow(),perfLock=perfUpload;
	D3DLOCKED_RECT d3dlr;
	RECT rect = { 0, 0, *pnWidth, *pnHeight };
	if (FAILED(sf2hdTexture->LockRect(0, &d3dlr, NULL, D3DLOCK_DISCARD)) || d3dlr.pBits == NULL) {
		return false;
	}
	Sf2hdPerfMark(11,Sf2hdPerfNow()-perfLock);
	for (int y = 0; y < *pnHeight; y++) {
		memcpy((unsigned char*)d3dlr.pBits + y * d3dlr.Pitch, pFrame + y * *pnWidth, *pnWidth * 4);
	}
	sf2hdTexture->UnlockRect(0);
	Sf2hdPerfMark(5,Sf2hdPerfNow()-perfUpload);
	sf2hdPresentTexture = sf2hdTexture;
	return true;
}

// 0038: HUD con alfa premultiplicado, dibujado con los vertices 4:3 ORIGINALES.
// Su posicion y escala no dependen del rectangulo del mundo ni de la relacion de ventana.
static void dx9AltSf2hdHud(const d3dvertex* base)
{
	const unsigned int* p=Sf2hdGetHud(); if (!p) return;
	const bool card=Sf2hdFrameOnGpu(); if (card && (!sfPaint.ok || !sfPaint.rt[1])) return;      // v25y FASE 4: el marcador tambien lo pinto la tarjeta
	if (!card && !sf2hdHudTexture && FAILED(pD3DDevice->CreateTexture(2048,1024,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,D3DPOOL_DEFAULT,&sf2hdHudTexture,NULL))) return;
	double perfUpload=Sf2hdPerfNow(),perfLock=perfUpload;
	const size_t pixels=size_t(1536)*896;
	if (!card) {
    // Igualdad BYTE A BYTE (no hash): HUD igual conserva su textura. No se
    // omite dibujarlo ni se deduce su validez de RAM, reloj o poses anteriores.
    const unsigned char* rows=Sf2hdGetHudRows();
    bool upload=sf2hdHudUploaded.size()!=pixels;
    if(!upload) {
        if(!rows)upload=memcmp(sf2hdHudUploaded.data(),p,pixels*4)!=0;
        else for(int y=0;y<896 && !upload;++y)if(rows[y] || sf2hdHudUploadedRows[y])
            upload=memcmp(sf2hdHudUploaded.data()+size_t(y)*1536,p+size_t(y)*1536,1536*4)!=0;
    }
    if(upload) {
        D3DLOCKED_RECT lr;
        if (FAILED(sf2hdHudTexture->LockRect(0,&lr,NULL,D3DLOCK_DISCARD))) return;
        Sf2hdPerfMark(11,Sf2hdPerfNow()-perfLock);
        for (int y=0;y<896;++y) memcpy((unsigned char*)lr.pBits+y*lr.Pitch,p+y*1536,1536*4);
        sf2hdHudTexture->UnlockRect(0);
        sf2hdHudUploaded.assign(p,p+pixels);
    }
	if(rows)memcpy(sf2hdHudUploadedRows,rows,896);else memset(sf2hdHudUploadedRows,1,896);
	}
	Sf2hdPerfMark(6,Sf2hdPerfNow()-perfUpload);
	d3dvertex v[4]; memcpy(v,base,sizeof(v));
	v[0].u=v[2].u=0; v[1].u=v[3].u=1536.0f/2048;
	v[0].v=v[1].v=0; v[2].v=v[3].v=896.0f/1024;
	pD3DDevice->SetTexture(0,card ? sfPaint.rt[1] : sf2hdHudTexture);
	DWORD ab,sb,db,aa,ao;
	pD3DDevice->GetRenderState(D3DRS_ALPHABLENDENABLE,&ab); pD3DDevice->GetRenderState(D3DRS_SRCBLEND,&sb); pD3DDevice->GetRenderState(D3DRS_DESTBLEND,&db);
	pD3DDevice->GetTextureStageState(0,D3DTSS_ALPHAARG1,&aa); pD3DDevice->GetTextureStageState(0,D3DTSS_ALPHAOP,&ao);
	pD3DDevice->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE); pD3DDevice->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
	pD3DDevice->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_ONE);
	pD3DDevice->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
	pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,v,sizeof(d3dvertex));
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE,ab); pD3DDevice->SetRenderState(D3DRS_SRCBLEND,sb); pD3DDevice->SetRenderState(D3DRS_DESTBLEND,db);
	pD3DDevice->SetTextureStageState(0,D3DTSS_ALPHAARG1,aa); pD3DDevice->SetTextureStageState(0,D3DTSS_ALPHAOP,ao);
}

static int dx9AltExit()
{
	sfAltActive = false;      // v25e
	VidSoftFXExit();

	dx9AltReleaseTexture();

	VidOverlayEnd();
	VidSFreeVidImage();

	if (pVidEffect) {
		delete pVidEffect;
		pVidEffect = NULL;
	}

	RELEASE(pEffect)
	RELEASE(pD3DDevice)
	RELEASE(pD3D)

	nRotateGame = 0;

	return 0;
}

static int dx9AltResize(int width, int height)
{
	if (!emuTexture) {
		if (FAILED(pD3DDevice->CreateTexture(width, height, 1, D3DUSAGE_DYNAMIC, textureFormat, D3DPOOL_DEFAULT, &emuTexture, NULL))) {
			return 1;
		}
	}

	return 0;
}

static int dx9AltTextureInit()
{
	if (nRotateGame & 1) {
		nVidImageWidth = nGameHeight;
		nVidImageHeight = nGameWidth;
	}
	else {
		nVidImageWidth = nGameWidth;
		nVidImageHeight = nGameHeight;
	}

	nGameImageWidth = nVidImageWidth;
	nGameImageHeight = nVidImageHeight;

	//nVidImageDepth = nVidScrnDepth;
	nVidImageDepth = 16;

	// Determine if we should use a texture format different from the screen format
	if ((bDrvOkay && VidSoftFXCheckDepth(nPreScaleEffect, 32) != 32) || (bDrvOkay && bVidForce16bitDx9Alt)) {
		nVidImageDepth = 16;
	}

	switch (nVidImageDepth) {
	case 32:
		textureFormat = D3DFMT_X8R8G8B8;
		break;
	case 24:
		textureFormat = D3DFMT_R8G8B8;
		break;
	case 16:
		textureFormat = D3DFMT_R5G6B5;
		break;
	case 15:
		textureFormat = D3DFMT_X1R5G5B5;
		break;
	}

	nVidImageBPP = (nVidImageDepth + 7) >> 3;
	nBurnBpp = nVidImageBPP;	// Set Burn library Bytes per pixel

	// Use our callback to get colors:
	SetBurnHighCol(nVidImageDepth);

	// Make the normal memory buffer
	if (VidSAllocVidImage()) {
		dx9AltExit();
		return 1;
	}

	nTextureWidth = GetTextureSize(nGameImageWidth * nPreScaleZoom);
	nTextureHeight = GetTextureSize(nGameImageHeight * nPreScaleZoom);

	if (dx9AltResize(nTextureWidth, nTextureHeight)) {
		return 1;
	}

	return 0;
}

// Vertex format:
//
// 0---------1
// |        /|
// |      /  |
// |    /    |
// |  /      |
// |/        |
// 2---------3
//
// (x,y) screen coords, in pixels
// (u,v) texture coords, betweeen 0.0 (top, left) to 1.0 (bottom, right)
static int dx9AltSetVertex(unsigned int px, unsigned int py, unsigned int pw, unsigned int ph, unsigned int tw, unsigned int th, unsigned int x, unsigned int y, unsigned int w, unsigned int h)
{
	// configure triangles
	// -0.5f is necessary in order to match texture alignment to display pixels
	float diff = -0.5f;
	if (nRotateGame & 1) {
		if (nRotateGame & 2) {
			vertex[2].x = vertex[3].x = (float)(y)+diff;
			vertex[0].x = vertex[1].x = (float)(y + h) + diff;
			vertex[1].y = vertex[3].y = (float)(x + w) + diff;
			vertex[0].y = vertex[2].y = (float)(x)+diff;
		} else {
			vertex[0].x = vertex[1].x = (float)(y)+diff;
			vertex[2].x = vertex[3].x = (float)(y + h) + diff;
			vertex[1].y = vertex[3].y = (float)(x)+diff;
			vertex[0].y = vertex[2].y = (float)(x + w) + diff;
		}
	}
	else {
		if (nRotateGame & 2) {
			vertex[1].x = vertex[3].x = (float)(y)+diff;
			vertex[0].x = vertex[2].x = (float)(y + h) + diff;
			vertex[2].y = vertex[3].y = (float)(x)+diff;
			vertex[0].y = vertex[1].y = (float)(x + w) + diff;
		} else {
			vertex[0].x = vertex[2].x = (float)(x)+diff;
			vertex[1].x = vertex[3].x = (float)(x + w) + diff;
			vertex[0].y = vertex[1].y = (float)(y)+diff;
			vertex[2].y = vertex[3].y = (float)(y + h) + diff;
		}
	}

	float rw = (float)w / (float)pw * (float)tw;
	float rh = (float)h / (float)ph * (float)th;
	vertex[0].u = vertex[2].u = (float)(px) / rw;
	vertex[1].u = vertex[3].u = (float)(px + w) / rw;
	vertex[0].v = vertex[1].v = (float)(py) / rh;
	vertex[2].v = vertex[3].v = (float)(py + h) / rh;

	// Z-buffer and RHW are unused for 2D blit, set to normal values
	vertex[0].z = vertex[1].z = vertex[2].z = vertex[3].z = 0.0f;
	vertex[0].rhw = vertex[1].rhw = vertex[2].rhw = vertex[3].rhw = 1.0f;

	// configure semi-transparent triangles
	if (bVidMotionBlur) {
		D3DCOLOR semiTrans = D3DCOLOR_ARGB(0x7F, 0xFF, 0xFF, 0xFF);
		transpVertex[0].x = vertex[0].x;
		transpVertex[0].y = vertex[0].y;
		transpVertex[0].z = vertex[0].z;
		transpVertex[0].rhw = vertex[0].rhw;
		transpVertex[0].color = semiTrans;
		transpVertex[0].u = vertex[0].u;
		transpVertex[0].v = vertex[0].v;
		transpVertex[1].x = vertex[1].x;
		transpVertex[1].y = vertex[1].y;
		transpVertex[1].z = vertex[1].z;
		transpVertex[1].rhw = vertex[1].rhw;
		transpVertex[1].color = semiTrans;
		transpVertex[1].u = vertex[1].u;
		transpVertex[1].v = vertex[1].v;
		transpVertex[2].x = vertex[2].x;
		transpVertex[2].y = vertex[2].y;
		transpVertex[2].z = vertex[2].z;
		transpVertex[2].rhw = vertex[2].rhw;
		transpVertex[2].color = semiTrans;
		transpVertex[2].u = vertex[2].u;
		transpVertex[2].v = vertex[2].v;
		transpVertex[3].x = vertex[3].x;
		transpVertex[3].y = vertex[3].y;
		transpVertex[3].z = vertex[3].z;
		transpVertex[3].rhw = vertex[3].rhw;
		transpVertex[3].color = semiTrans;
		transpVertex[3].u = vertex[3].u;
		transpVertex[3].v = vertex[3].v;
	}

	return 0;
}

static void dx9AltDrawOSD()
{
	extern bool bEditActive;
	if (bEditActive) {
		VidOverlaySetChatInput(EditText);
	}

	VidOverlayRender(Dest, nGameWidth, nGameHeight, bVidDX9Scanlines ? (nVidScanIntensity & 0xFF) : 0.f);
}

static int dx9AltSetHardFX(int nHardFX)
{
	// cutre reload
	//static bool reload = true; if (GetAsyncKeyState(VK_CONTROL)) { if (reload) { nDX9HardFX = 0; reload = false; } } else reload = true;
	
	if (nHardFX == nDX9HardFX)
	{
		return 0;
	}
	

	nDX9HardFX = nHardFX;

	if (pVidEffect) {
		delete pVidEffect;
		pVidEffect = NULL;
	}
	
	if (nDX9HardFX == 0)
	{
		return 0;
	}

	// HardFX
	pVidEffect = new VidEffect(pD3DDevice);
	int r = pVidEffect->Load(HardFXFilenames[nHardFX - 1]);

	if (r == 0)
	{
		// common parameters
		pVidEffect->SetParamFloat2("texture_size", nTextureWidth, nTextureHeight);
		pVidEffect->SetParamFloat2("video_size", (nRotateGame ? nGameHeight : nGameWidth) + 0.5f, nRotateGame ? nGameWidth : nGameHeight + 0.5f);
	}

	return r;
}


static int dx9AltInit()
{
	if (hScrnWnd == NULL) {
		return 1;
	}

	hVidWnd = hScrnWnd;

	// Get pointer to Direct3D
	if (bVidDX9LegacyRenderer) {
		pD3D = (IDirect3D9Ex *)Direct3DCreate9(D3D_SDK_VERSION);
	}
	else {
		Direct3DCreate9Ex(D3D_SDK_VERSION, &pD3D);
	}
	if (pD3D == NULL) {
		dx9AltExit();
		return 1;
	}

	nRotateGame = 0;
	nGameWidth = 640;
	nGameHeight = 480;
	if (bDrvOkay) {
		if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
			if (nVidRotationAdjust & 1) {
				nRotateGame |= (nVidRotationAdjust & 2);
			}
			else {
				nRotateGame |= 1;
			}
		}

		if (BurnDrvGetFlags() & BDF_ORIENTATION_FLIPPED) {
			nRotateGame ^= 2;
		}

		// Get the game screen size
		BurnDrvGetVisibleSize(&nGameWidth, &nGameHeight);
	}
	else {
		return 0;
	}

	nD3DAdapter = D3DADAPTER_DEFAULT;
	if (nRotateGame & 1 && VerScreen[0]) {
		nD3DAdapter = dx9GetAdapter(VerScreen);
	}
	else {
		if (HorScreen[0]) {
			nD3DAdapter = dx9GetAdapter(HorScreen);
		}
	}

	// check selected adapter
	D3DDISPLAYMODE dm;
	pD3D->GetAdapterDisplayMode(nD3DAdapter, &dm);

	memset(&d3dpp, 0, sizeof(d3dpp));
	if (nVidFullscreen) {
		VidSDisplayScoreInfo ScoreInfo;
		if (dx9AltSelectFullscreenMode(&ScoreInfo)) {
			dx9AltExit();
			return 1;
		}
		d3dpp.BackBufferWidth = ScoreInfo.nBestWidth;
		d3dpp.BackBufferHeight = ScoreInfo.nBestHeight;
		d3dpp.BackBufferFormat = (nVidDepth == 16) ? D3DFMT_R5G6B5 : D3DFMT_X8R8G8B8;
		d3dpp.SwapEffect = D3DSWAPEFFECT_FLIP;
		d3dpp.BackBufferCount = bVidTripleBuffer ? 2 : 1;
		d3dpp.hDeviceWindow = hVidWnd;
		d3dpp.Windowed = bVidDX9WinFullscreen;
		d3dpp.FullScreen_RefreshRateInHz = D3DPRESENT_RATE_DEFAULT;
		d3dpp.PresentationInterval = bVidVSync ? D3DPRESENT_INTERVAL_DEFAULT : D3DPRESENT_INTERVAL_IMMEDIATE;
		if (bVidDX9WinFullscreen) {
			d3dpp.SwapEffect = bVidVSync || bVidDX9LegacyRenderer ? D3DSWAPEFFECT_COPY : D3DSWAPEFFECT_FLIPEX;
			MoveWindow(hScrnWnd, 0, 0, d3dpp.BackBufferWidth, d3dpp.BackBufferHeight, TRUE);
		}
	} else {
		RECT rect;
		GetClientRect(hVidWnd, &rect);
		d3dpp.BackBufferWidth = rect.right - rect.left;
		d3dpp.BackBufferHeight = rect.bottom - rect.top;
		d3dpp.BackBufferFormat = D3DFMT_UNKNOWN;
		d3dpp.SwapEffect = bVidVSync || bVidDX9LegacyRenderer ? D3DSWAPEFFECT_COPY : D3DSWAPEFFECT_FLIPEX;
		d3dpp.BackBufferCount = 1;
		d3dpp.hDeviceWindow = hVidWnd;
		d3dpp.Windowed = TRUE;
		d3dpp.PresentationInterval = bVidVSync ? D3DPRESENT_INTERVAL_DEFAULT : D3DPRESENT_INTERVAL_IMMEDIATE;
	}

	D3DDISPLAYMODEEX dmex;
	dmex.Format = d3dpp.BackBufferFormat;
	dmex.Width = d3dpp.BackBufferWidth;
	dmex.Height = d3dpp.BackBufferHeight;
	dmex.RefreshRate = d3dpp.FullScreen_RefreshRateInHz;
	dmex.ScanLineOrdering = D3DSCANLINEORDERING_UNKNOWN;
	dmex.Size = sizeof(D3DDISPLAYMODEEX);

	DWORD dwBehaviorFlags = D3DCREATE_FPU_PRESERVE;
	dwBehaviorFlags |= bVidHardwareVertex ? D3DCREATE_HARDWARE_VERTEXPROCESSING : D3DCREATE_SOFTWARE_VERTEXPROCESSING;
#ifdef _DEBUG
	dwBehaviorFlags |= D3DCREATE_DISABLE_DRIVER_MANAGEMENT;
#endif

	HRESULT hRet;
	if (bVidDX9LegacyRenderer) {
		hRet = pD3D->CreateDevice(nD3DAdapter, D3DDEVTYPE_HAL, hVidWnd, dwBehaviorFlags, &d3dpp, (IDirect3DDevice9 **)&pD3DDevice);
	} else {
		hRet = pD3D->CreateDeviceEx(nD3DAdapter, D3DDEVTYPE_HAL, hVidWnd, dwBehaviorFlags, &d3dpp, d3dpp.Windowed ? NULL : &dmex, &pD3DDevice);
	}

	if (FAILED(hRet)) {
		if (nVidFullscreen) {
			FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_UI_FULL_PROBLEM), d3dpp.BackBufferWidth, d3dpp.BackBufferHeight, d3dpp.BackBufferFormat, d3dpp.FullScreen_RefreshRateInHz);
			if (bVidArcaderes && (d3dpp.BackBufferWidth != 320 && d3dpp.BackBufferHeight != 240)) {
				FBAPopupAddText(PUF_TEXT_DEFAULT, MAKEINTRESOURCE(IDS_ERR_UI_FULL_CUSTRES));
			}
			FBAPopupDisplay(PUF_TYPE_ERROR);
		}

		dx9AltExit();
		return 1;
	}

	{
		nVidScrnWidth = d3dpp.BackBufferWidth;
		nVidScrnHeight = d3dpp.BackBufferHeight;
		nVidScrnDepth = (dm.Format == D3DFMT_R5G6B5) ? 16 : 32;
	}

	nRotateGame = 0;
	nDX9HardFX = -1;

	if (bDrvOkay) {
		// Get the game screen size
		BurnDrvGetVisibleSize(&nGameWidth, &nGameHeight);

		if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
			if (nVidRotationAdjust & 1) {
				int n = nGameWidth;
				nGameWidth = nGameHeight;
				nGameHeight = n;
				nRotateGame |= (nVidRotationAdjust & 2);
			}
			else {
				nRotateGame |= 1;
			}
		}

		if (BurnDrvGetFlags() & BDF_ORIENTATION_FLIPPED) {
			nRotateGame ^= 2;
		}
	}

	// enable vertex alpha blending
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
	pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	// apply vertex alpha values to texture
	pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

	// for filter
	nPreScale = 3;
	nPreScaleZoom = 2;
	nPreScaleEffect = 0;
	if (bDrvOkay) {
		nPreScaleEffect = nVidBlitterOpt[nVidSelect] & 0xFF;
		nPreScaleZoom = VidSoftFXGetZoom(nPreScaleEffect);
	}

	// Initialize the buffer surfaces
	if (dx9AltTextureInit()) {
		dx9AltExit();
		return 1;
	}

	if (nPreScaleEffect) {
		if (VidSoftFXInit(nPreScaleEffect, 0)) {
			dx9AltExit();
			return 1;
		}
	}

	nImageWidth = 0;
	nImageHeight = 0;

	pD3DDevice->SetRenderState(D3DRS_ZENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_LIGHTING, FALSE);
	pD3DDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);

	// Overlay
	VidOverlayInit(pD3DDevice);

	// v25e: pantalla de carga desde que existe el dispositivo (una vez por proceso; el avance real empieza en el primer cuadro)
	sfAltActive = true;
	{ extern int Sf2hdLoadingWanted(); extern const wchar_t* Sf2hdLoadingTag(); extern const char* Sf2hdLoadingBackground();
	  if (Sf2hdLoadingWanted()) Sf2hdLoadingFrame(0.0f, SfT(SFT_CARGA_INICIO), Sf2hdLoadingTag(), Sf2hdLoadingBackground()); }

	return 0;
}

static int dx9AltReset()
{
	dx9AltReleaseTexture();

	if (FAILED(pD3DDevice->Reset(&d3dpp))) {
		return 1;
	}

	pD3DDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
	pD3DDevice->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
	pD3DDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	pD3DDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	// apply vertex alpha values to texture
	pD3DDevice->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

	dx9AltTextureInit();

	nImageWidth = 0;
	nImageHeight = 0;

	return 0;
}

static int dx9AltScale(RECT* rect, int width, int height)
{
	if (nVidBlitterOpt[nVidSelect] & 0x0100) {
		return VidSoftFXScale(rect, width, height);
	}
	return VidSScaleImage(rect, width, height, bVidScanRotate);
}

static void VidSCpyImg32(unsigned char* dst, unsigned int dstPitch, unsigned char *src, unsigned int srcPitch, unsigned short width, unsigned short height)
{
	// fast, iterative C version
	// copies an width*height array of visible pixels from src to dst
	// srcPitch and dstPitch are the number of garbage bytes after a scanline
	register unsigned short lineSize = width << 2;

	while (height--) {
		memcpy(dst, src, lineSize);
		src += srcPitch;
		dst += dstPitch;
	}
}

static void VidSCpyImg16(unsigned char* dst, unsigned int dstPitch, unsigned char *src, unsigned int srcPitch, unsigned short width, unsigned short height)
{
	register unsigned short lineSize = width << 1;

	while (height--) {
		memcpy(dst, src, lineSize);
		src += srcPitch;
		dst += dstPitch;
	}
}

// Copy BlitFXsMem to pddsBlitFX
static int dx9AltRender()
{
	bool bLuaPending = false;		// SF2HD: los guiones de Lua dibujaron y aun no se han mezclado con la imagen original
	GetClientRect(hVidWnd, &Dest);

	if (bVidArcaderes) {
		Dest.left = (Dest.right + Dest.left) / 2;
		Dest.left -= nGameWidth / 2;
		Dest.right = Dest.left + nGameWidth;

		Dest.top = (Dest.top + Dest.bottom) / 2;
		Dest.top -= nGameHeight / 2;
		Dest.bottom = Dest.top + nGameHeight;
	}
	else {
		dx9AltScale(&Dest, nGameWidth, nGameHeight);
	}

	{
		int nNewImageWidth = nRotateGame ? (Dest.bottom - Dest.top) : (Dest.right - Dest.left);
		int nNewImageHeight = nRotateGame ? (Dest.right - Dest.left) : (Dest.bottom - Dest.top);

		if (nImageWidth != nNewImageWidth || nImageHeight != nNewImageHeight) {
			nImageWidth = nNewImageWidth;
			nImageHeight = nNewImageHeight;

			int nWidth = nGameImageWidth;
			int nHeight = nGameImageHeight;

			if (nPreScaleEffect) {
				if (nPreScale & 1) {
					nWidth *= nPreScaleZoom;
				}
				if (nPreScale & 2) {
					nHeight *= nPreScaleZoom;
				}
			}

			dx9AltSetVertex(0, 0, nWidth, nHeight, nTextureWidth, nTextureHeight, nRotateGame ? Dest.top : Dest.left, nRotateGame ? Dest.left : Dest.top, nImageWidth, nImageHeight);

			if (pVidEffect && pVidEffect->IsValid())
				pVidEffect->SetParamFloat2("output_size", nImageWidth, nImageHeight);
		}
	}

	{
		// Copy the game image onto a texture for rendering
		D3DLOCKED_RECT d3dlr;
		emuTexture->LockRect(0, &d3dlr, 0, 0);
		if (d3dlr.pBits) {
			int pitch = d3dlr.Pitch;
			unsigned char* pd = (unsigned char*)d3dlr.pBits;

			if (nPreScaleEffect) {
				VidFilterApplyEffect(pd, pitch);
			}
			else {
				unsigned char* ps = pVidImage + nVidImageLeft * nVidImageBPP;
				int s = nVidImageWidth * nVidImageBPP;

				switch (nVidImageDepth) {
				case 32:
					VidSCpyImg32(pd, pitch, ps, s, nVidImageWidth, nVidImageHeight);
					break;
				case 16:
					VidSCpyImg16(pd, pitch, ps, s, nVidImageWidth, nVidImageHeight);
					break;
				}
			}

			// SF2HD: si se espera un cuadro HD, los guiones se pintan encima de el (sf2hd_lua_draw.h) y no sobre esta imagen
			if (kNetLua && FBA_LuaGuiCall(pd, nVidImageWidth, nVidImageHeight, nVidImageBPP, pitch)) {
				if (Sf2hdLuaExpectHd()) bLuaPending = true; else FBA_LuaGuiBlend(pd, nVidImageWidth, nVidImageHeight, nVidImageBPP, pitch);
			}

			emuTexture->UnlockRect(0);
		}
	}

	pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, bVidDX9Bilinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
	pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, bVidDX9Bilinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);

	// draw the current frame to the screen
	pD3DDevice->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 0.0f, 0);

	// SF2HD: when a composed HD frame exists for this image, present it instead of the
	// native texture. Anything else (HD off, unknown content, other games) falls through
	// to the unmodified path below.
	int nSf2hdWidth = 0, nSf2hdHeight = 0;
	sfVisY0 = 0.0f; sfVisY1 = 896.0f;      // v30f: 4:3, fundido entre vistas o sin luz: todas
	if (sfLigera && Sf2hdGetLight() && Sf2hdWideView()) {      // las mismas cuentas de la presentacion (0038c, mas abajo); el ancla de la camara ya se integro para este cuadro. Dos filas HD de margen
		RECT box; GetClientRect(hVidWnd, &box); const int w = box.right - box.left, h = box.bottom - box.top; float vw = float(w), vh = vw * 9 / 16; if (vh > h) { vh = float(h); vw = vh * 16 / 9; }
		const float vy = (h - vh) / 2, bw = vertex[1].x - vertex[0].x, bh = vertex[2].y - vertex[0].y; float zoom, anchor, t; Sf2hdZoomGeometry(&zoom, &anchor, &t);
		if (t >= 1.0f && bw > 0 && bh > 0 && vh > 0) { if (zoom == 0) zoom = max(vw / bw, vh / bh); const float th = bh * zoom, ty = vy - (th - vh) * Sf2hdPresentAnchor(max(0.0f, 224.0f - 224.0f * vh / th)) - 0.5f;
			sfVisY0 = max(0.0f, (max(0.0f, vy) - ty - 0.5f) / th * 896.0f - 2.0f); sfVisY1 = min(896.0f, (min(float(h), vy + vh) - ty - 0.5f) / th * 896.0f + 2.0f); if (sfVisY1 - sfVisY0 < 64.0f) { sfVisY0 = 0.0f; sfVisY1 = 896.0f; } } }
	SfGloboLoad();      // v27
	bool bSf2hdUploaded = dx9AltSf2hdUpload(&nSf2hdWidth, &nSf2hdHeight);
	Sf2hdReportPresented(bSf2hdUploaded);
	const bool bLuaHd = bSf2hdUploaded ? !Sf2hdOriginalView() : Sf2hdLuaCrisp() != 0; Sf2hdLuaPresented(bLuaHd, bSf2hdUploaded && bLuaHd);
	if (bLuaPending && !bLuaHd) {		// HD apagado o vista ORIGINAL: los guiones, como siempre, sobre la imagen de 384x224
		D3DLOCKED_RECT lr;
		if (SUCCEEDED(emuTexture->LockRect(0, &lr, 0, 0))) { FBA_LuaGuiBlend((unsigned char*)lr.pBits, nVidImageWidth, nVidImageHeight, nVidImageBPP, lr.Pitch); emuTexture->UnlockRect(0); }
	}
	if (bSf2hdUploaded) {
		d3dvertex hdVertex[4];
		memcpy(hdVertex, vertex, sizeof(hdVertex));
		// 0038c: escala UNIFORME relativa a los vertices 4:3; recorte en la
		// ventana 16:9. El HUD conserva EXACTAMENTE vertex, fuera del scissor.
		DWORD oldScissor=FALSE;RECT oldRect;bool clip=Sf2hdWideView()!=0;
		RECT luaView={LONG(vertex[0].x+1),LONG(vertex[0].y+1),LONG(vertex[1].x+1),LONG(vertex[2].y+1)};		// SF2HD: parte visible, para los guiones de Lua
		pD3DDevice->GetRenderState(D3DRS_SCISSORTESTENABLE,&oldScissor);pD3DDevice->GetScissorRect(&oldRect);
		if(clip) {
			RECT box;GetClientRect(hVidWnd,&box);int w=box.right-box.left,h=box.bottom-box.top;
			float vw=float(w),vh=vw*9/16;if(vh>h){vh=float(h);vw=vh*16/9;}
			float vx=(w-vw)/2,vy=(h-vh)/2;
			float bw=vertex[1].x-vertex[0].x,bh=vertex[2].y-vertex[0].y;
			float zoom,anchor,t;Sf2hdZoomGeometry(&zoom,&anchor,&t);
			if(zoom==0) zoom=max(vw/bw,vh/bh);
			anchor=Sf2hdPresentAnchor(max(0.0f,224.0f-224.0f*vh/(bh*zoom))); // 0038d: viewport real
			float tw=bw*zoom,th=bh*zoom,tx=vx+(vw-tw)/2-0.5f,ty=vy-(th-vh)*anchor-0.5f;
            // 0038h: geometria REAL GPU optativa. No modifica vertices.
            if(getenv("SF2HD_VIEW_TRACE_GPU")) {
                static FILE* f=NULL;if(!f){f=fopen(getenv("SF2HD_VIEW_TRACE_GPU"),"w");if(f){setvbuf(f,NULL,_IOFBF,65536);fputs("frame,scale_x,scale_y,zoom,y0,vw,vh,tw,th,phase\n",f);}}
                if(f){_locale_t l=_create_locale(LC_NUMERIC,"C");_fprintf_l(f,"%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g\n",l,unsigned(nCurrentFrame),tw/1536.0f,th/896.0f,zoom,anchor*max(0.0f,224.0f-224.0f*vh/(bh*zoom)),vw,vh,tw,th,t);_free_locale(l);if(nCurrentFrame%120==0)fflush(f);}
            }

			for(int i=0;i<4;++i) {
				float x=(i&1) ? tx+tw : tx,y=i>=2 ? ty+th : ty;
				hdVertex[i].x=vertex[i].x+(x-vertex[i].x)*t;
				hdVertex[i].y=vertex[i].y+(y-vertex[i].y)*t;
			}
			RECT crop={LONG(vertex[0].x+0.5f+(vx-vertex[0].x-0.5f)*t+0.5f),LONG(vertex[0].y+0.5f+(vy-vertex[0].y-0.5f)*t+0.5f),LONG(vertex[1].x+0.5f+(vx+vw-vertex[1].x-0.5f)*t+0.5f),LONG(vertex[2].y+0.5f+(vy+vh-vertex[2].y-0.5f)*t+0.5f)};
			crop.left=max(0L,crop.left);crop.top=max(0L,crop.top);crop.right=min(LONG(w),crop.right);crop.bottom=min(LONG(h),crop.bottom);
			pD3DDevice->SetScissorRect(&crop);pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE,TRUE);luaView=crop;
		}

		float fMaxU = (float)nSf2hdWidth / SF2HD_TEXTURE_WIDTH, fMaxV = (float)nSf2hdHeight / SF2HD_TEXTURE_HEIGHT;
		hdVertex[0].u = hdVertex[2].u = 0.0f; hdVertex[1].u = hdVertex[3].u = fMaxU;
		hdVertex[0].v = hdVertex[1].v = 0.0f; hdVertex[2].v = hdVertex[3].v = fMaxV;
		pD3DDevice->SetSamplerState(0, D3DSAMP_MINFILTER, Sf2hdOriginalView() ? D3DTEXF_POINT : D3DTEXF_LINEAR);
		pD3DDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, Sf2hdOriginalView() ? D3DTEXF_POINT : D3DTEXF_LINEAR);
		pD3DDevice->BeginScene();
		if (!SfGloboDraw()) {      // v27: el globo y la interfaz, en vez del cuadro
		const bool bLuaNative = !bLuaHd && Sf2hdLuaList() != NULL;		// vista ORIGINAL con un guion dibujando: la imagen original, que ya lo lleva encima
		pD3DDevice->SetTexture(0, bLuaNative ? emuTexture : sf2hdPresentTexture ? sf2hdPresentTexture : sf2hdTexture);      // v24 LUZ: cuadro iluminado si lo hay
		pD3DDevice->SetFVF(D3DFVF_LVERTEX2);
		pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, bLuaNative ? vertex : hdVertex, sizeof(d3dvertex));
		}
		pD3DDevice->SetRenderState(D3DRS_SCISSORTESTENABLE,oldScissor);pD3DDevice->SetScissorRect(&oldRect);
		if (bLuaHd) SfLuaDraw(hdVertex, luaView, 1, vertex);		// guiones de Lua: lo pegado al mundo, bajo el marcador
		dx9AltSf2hdHud(vertex);
		if (bLuaHd) SfLuaDraw(vertex, luaView, 0, vertex);		// y lo demas, en su caja 4:3
		SfCineDraw();      // v27: pantalla de VS
		SfVsDraw();        // VERSUS LOCAL: contador y pantalla de escenario
		SfTrainingLegend();
		SfMenuDraw();      // v24c
		// The HD surface is presented clean: no scanlines, CRT shader or software filter on top of it.
		// The user's settings are not modified and apply again as soon as HD is off.
		{
			extern bool bEditActive;
			if (bEditActive) {
				VidOverlaySetChatInput(EditText);
			}
			const wchar_t* notice=Sf2hdViewNotice(); if (notice) VidOverlaySetSystemMessage(notice);
			VidOverlayRender(Dest, nGameWidth, nGameHeight, 0.f);
		}
		pD3DDevice->EndScene();

		return 0;
	}

	pD3DDevice->BeginScene();
	{
		pD3DDevice->SetTexture(0, emuTexture);
		pD3DDevice->SetFVF(D3DFVF_LVERTEX2);
		if (pVidEffect && pVidEffect->IsValid()) {
			pVidEffect->Begin();
			pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertex, sizeof(d3dvertex));
			pVidEffect->End();
		}
		else {
			pD3DDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertex, sizeof(d3dvertex));
		}
		if (bLuaHd) {		// SF2HD: cuadro sin arte HD (el arranque): los guiones salen igual de nitidos
			RECT v = { LONG(vertex[0].x + 1), LONG(vertex[0].y + 1), LONG(vertex[1].x + 1), LONG(vertex[2].y + 1) };
			SfLuaDraw(vertex, v, 1, vertex); SfLuaDraw(vertex, v, 0, vertex);
		}
		dx9AltDrawOSD();
		SfCineDraw();      // v27: pantalla de VS
		SfVsDraw();        // VERSUS LOCAL: contador y pantalla de escenario
		SfTrainingLegend();
		SfMenuDraw();      // v24c
	}
	pD3DDevice->EndScene();

	dx9AltSetHardFX(nVidDX9HardFX);

	return 0;
}

// Run one frame and render the screen
static int dx9AltFrame(bool bRedraw)	// bRedraw = 0
{
	if (pVidImage == NULL) {
		return 1;
	}

	HRESULT nCoopLevel = pD3DDevice->TestCooperativeLevel();
	if (nCoopLevel != D3D_OK) {		// We've lost control of the screen
		if (nCoopLevel != D3DERR_DEVICENOTRESET) {
			return 1;
		}

		if (dx9AltReset()) {
			return 1;
		}

		return 1;            // Skip this frame, pBurnDraw pointer not valid (dx9AltReset() -> dx9AltTextureInit() -> VidSAllocVidImage())
	}

	double perfSim=Sf2hdPerfNow();
	if (bDrvOkay) {
		if (bRedraw) {
            Sf2hdResetCamera(); // redraw tras cargar/restaurar: reinicio local				// Redraw current frame
			if (BurnDrvRedraw()) {
				BurnDrvFrame();		// No redraw function provided, advance one frame
			}
		}
		else {
			BurnDrvFrame();			// Run one frame and draw the screen
		}

		if ((BurnDrvGetFlags() & BDF_16BIT_ONLY) && pVidTransCallback)
			pVidTransCallback();
	}

	Sf2hdPerfMark(9,Sf2hdPerfNow()-perfSim);
	return 0;
}

// Paint the BlitFX surface onto the primary surface
static int dx9AltPaint(int bValidate)
{
	if (!bDrvOkay) {
		return 0;
	}

	if (pD3DDevice->TestCooperativeLevel()) {	// We've lost control of the screen
		return 1;
	}

	SfStoreTick();       // v25y FASE 3: sale en la primera linea si gpu_store=0
	SfPaintTick();       // v25y FASE 4: igual, si gpu_compose=0
	double perfRender=Sf2hdPerfNow();SfPerfGpuBegin();
	dx9AltRender();
	SfPerfGpuEnd();Sf2hdPerfMark(7,Sf2hdPerfNow()-perfRender);
	// 0038: evidencia optativa de la salida FINAL, despues de mezclar mundo/HUD/aviso.
	// Ninguna captura ni lectura GPU si SF2HD_DUMP_SCREEN no esta presente.
	extern int Sf2hdWantsScreenDump(); extern void Sf2hdScreenDump(const void*,int,int,int);
	if (Sf2hdWantsScreenDump()) {
		IDirect3DSurface9 *gpu=NULL,*cpu=NULL; D3DSURFACE_DESC d;
		if (SUCCEEDED(pD3DDevice->GetRenderTarget(0,&gpu))) {
			gpu->GetDesc(&d);
			if (SUCCEEDED(pD3DDevice->CreateOffscreenPlainSurface(d.Width,d.Height,d.Format,D3DPOOL_SYSTEMMEM,&cpu,NULL)) && SUCCEEDED(pD3DDevice->GetRenderTargetData(gpu,cpu))) {
				D3DLOCKED_RECT lr; if (SUCCEEDED(cpu->LockRect(&lr,NULL,D3DLOCK_READONLY))) { Sf2hdScreenDump(lr.pBits,d.Width,d.Height,lr.Pitch); cpu->UnlockRect(); }
			}
			if(cpu) cpu->Release(); gpu->Release();
		}
	}
	double perfPresent=Sf2hdPerfNow();
	pD3DDevice->Present(NULL, NULL, NULL, NULL);
	Sf2hdPerfMark(8,Sf2hdPerfNow()-perfPresent);
	if(Sf2hdPerfEnabled()){RECT perfRect;GetClientRect(hVidWnd,&perfRect);Sf2hdPerfEnd(perfRect.right,perfRect.bottom);}

	return 0;
}

static int dx9AltGetSettings(InterfaceInfo* pInfo)
{
	if (nVidFullscreen) {
		if (bVidTripleBuffer) {
			IntInfoAddStringModule(pInfo, _T("Using a triple buffer"));
		}
		else {
			IntInfoAddStringModule(pInfo, _T("Using a double buffer"));
		}
	}

	if (bDrvOkay) {
		TCHAR szString[MAX_PATH] = _T("");

		_sntprintf(szString, MAX_PATH, _T("Prescaling using %s (%ix zoom)"), VidSoftFXGetEffect(nPreScaleEffect), nPreScaleZoom);
		IntInfoAddStringModule(pInfo, szString);
	}

	if (bVidDX9Bilinear) {
		IntInfoAddStringModule(pInfo, _T("Applying linear filter"));
	}
	else {
		IntInfoAddStringModule(pInfo, _T("Applying point filter"));
	}

	if (bVidMotionBlur) {
		IntInfoAddStringModule(pInfo, _T("Applying motion blur effect"));
	}

	if (bVidDX9Scanlines) {
		IntInfoAddStringModule(pInfo, _T("Drawing scanlines"));
	}

	return 0;
}

// The Video Output plugin:
struct VidOut VidOutDX9Alt = { dx9AltInit, dx9AltExit, dx9AltFrame, dx9AltPaint, dx9AltScale, dx9AltGetSettings, _T("DirectX9 Alternate video output") };
