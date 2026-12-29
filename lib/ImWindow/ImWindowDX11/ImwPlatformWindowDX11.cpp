
#include "ImwPlatformWindowDX11.h"

#include "ImwWindowManagerDX11.h"
#include "imgui.h"

#include <d3dcommon.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <dcomp.h>

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif

struct VERTEX_CONSTANT_BUFFER
{
	float        mvp[4][4];
};

// Backup DX state that will be modified to restore it afterwards (unfortunately this is very ugly looking and verbose. Close your eyes!)
struct BACKUP_DX11_STATE
{
	UINT                        ScissorRectsCount, ViewportsCount;
	D3D11_RECT                  ScissorRects[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
	D3D11_VIEWPORT              Viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
	ID3D11RasterizerState*      RS;
	ID3D11BlendState*           BlendState;
	FLOAT                       BlendFactor[4];
	UINT                        SampleMask;
	ID3D11ShaderResourceView*   PSShaderResource;
	ID3D11SamplerState*         PSSampler;
	ID3D11PixelShader*          PS;
	ID3D11VertexShader*         VS;
	UINT                        PSInstancesCount, VSInstancesCount;
	ID3D11ClassInstance*        PSInstances[256], *VSInstances[256];   // 256 is max according to PSSetShader documentation
	D3D11_PRIMITIVE_TOPOLOGY    PrimitiveTopology;
	ID3D11Buffer*               IndexBuffer, *VertexBuffer, *VSConstantBuffer;
	UINT                        IndexBufferOffset, VertexBufferStride, VertexBufferOffset;
	DXGI_FORMAT                 IndexBufferFormat;
	ID3D11InputLayout*          InputLayout;

	void						Backup(ID3D11DeviceContext* pDeviceContext)
	{
		ScissorRectsCount = ViewportsCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		pDeviceContext->RSGetScissorRects(&ScissorRectsCount, ScissorRects);
		pDeviceContext->RSGetViewports(&ViewportsCount, Viewports);
		pDeviceContext->RSGetState(&RS);
		pDeviceContext->OMGetBlendState(&BlendState, BlendFactor, &SampleMask);
		pDeviceContext->PSGetShaderResources(0, 1, &PSShaderResource);
		pDeviceContext->PSGetSamplers(0, 1, &PSSampler);
		PSInstancesCount = VSInstancesCount = 256;
		pDeviceContext->PSGetShader(&PS, PSInstances, &PSInstancesCount);
		pDeviceContext->VSGetShader(&VS, VSInstances, &VSInstancesCount);
		pDeviceContext->VSGetConstantBuffers(0, 1, &VSConstantBuffer);
		pDeviceContext->IAGetPrimitiveTopology(&PrimitiveTopology);
		pDeviceContext->IAGetIndexBuffer(&IndexBuffer, &IndexBufferFormat, &IndexBufferOffset);
		pDeviceContext->IAGetVertexBuffers(0, 1, &VertexBuffer, &VertexBufferStride, &VertexBufferOffset);
		pDeviceContext->IAGetInputLayout(&InputLayout);
	}

	void						Restore(ID3D11DeviceContext* pDeviceContext)
	{
		pDeviceContext->RSSetScissorRects(ScissorRectsCount, ScissorRects);
		pDeviceContext->RSSetViewports(ViewportsCount, Viewports);
		pDeviceContext->RSSetState(RS); if (RS) RS->Release();
		pDeviceContext->OMSetBlendState(BlendState, BlendFactor, SampleMask); if (BlendState) BlendState->Release();
		pDeviceContext->PSSetShaderResources(0, 1, &PSShaderResource); if (PSShaderResource) PSShaderResource->Release();
		pDeviceContext->PSSetSamplers(0, 1, &PSSampler); if (PSSampler) PSSampler->Release();
		pDeviceContext->PSSetShader(PS, PSInstances, PSInstancesCount); if (PS) PS->Release();
		for (UINT i = 0; i < PSInstancesCount; i++) if (PSInstances[i]) PSInstances[i]->Release();
		pDeviceContext->VSSetShader(VS, VSInstances, VSInstancesCount); if (VS) VS->Release();
		pDeviceContext->VSSetConstantBuffers(0, 1, &VSConstantBuffer); if (VSConstantBuffer) VSConstantBuffer->Release();
		for (UINT i = 0; i < VSInstancesCount; i++) if (VSInstances[i]) VSInstances[i]->Release();
		pDeviceContext->IASetPrimitiveTopology(PrimitiveTopology);
		pDeviceContext->IASetIndexBuffer(IndexBuffer, IndexBufferFormat, IndexBufferOffset); if (IndexBuffer) IndexBuffer->Release();
		pDeviceContext->IASetVertexBuffers(0, 1, &VertexBuffer, &VertexBufferStride, &VertexBufferOffset); if (VertexBuffer) VertexBuffer->Release();
		pDeviceContext->IASetInputLayout(InputLayout); if (InputLayout) InputLayout->Release();
	}
};

#define SHADER_SOURCE(...) #__VA_ARGS__

static const char* c_pVertexShader = SHADER_SOURCE(
	cbuffer vertexBuffer : register(b0)
	{
		float4x4 ProjectionMatrix;
	};

	struct VS_INPUT
	{
		float2 pos : POSITION;
		float4 col : COLOR0;
		float2 uv  : TEXCOORD0;
	};

	struct PS_INPUT
	{
		float4 pos : SV_POSITION;
		float4 col : COLOR0;
		float2 uv  : TEXCOORD0;
	};

	PS_INPUT main(VS_INPUT input)
	{
		PS_INPUT output;
		output.pos = mul( ProjectionMatrix, float4(input.pos.xy, 0.f, 1.f));
		output.col = input.col;
		output.uv  = input.uv;
		return output;
	}
);

static const char* c_pPixelShader = SHADER_SOURCE(
	struct PS_INPUT
	{
		float4 pos : SV_POSITION;
		float4 col : COLOR0;
		float2 uv  : TEXCOORD0;
	};

	sampler sampler0;
	Texture2D texture0;

	float4 main(PS_INPUT input) : SV_Target
	{
		float4 out_col = input.col * texture0.Sample(sampler0, input.uv);
		return out_col;
	}
);

using namespace ImWindow;

ImwPlatformWindowDX11::ImwPlatformWindowDX11(EPlatformWindowType eType, bool bCreateState)
	: ImwPlatformWindowEasyWindow(eType, bCreateState)
	, m_pDXGISwapChain(NULL)
	, m_pDX11RenderTargetView(NULL)
	, m_bCompositionSwapChain(false)
	, m_bSynchronousResizePresent(false)
	, m_bHasRenderedOnce(false)
	, m_bInBeforeResize(false)
	, m_bClipDirty(false)
	, m_bPendingDeferredResize(false)
	, m_iPendingWidth(0)
	, m_iPendingHeight(0)
	, m_iSwapChainWidth(0)
	, m_iSwapChainHeight(0)
	, m_iClientWidth(0)
	, m_iClientHeight(0)
	, m_iClipWidth(0)
	, m_iClipHeight(0)
	, m_pDCompDevice(NULL)
	, m_pDCompTarget(NULL)
	, m_pDCompVisual(NULL)
	// Shared
	, m_pDXGIFactory( NULL )
	, m_pDX11Device( NULL )
	, m_pDX11DeviceContext( NULL )
	, m_pDX11FontTexture( NULL )
	, m_pDX11FontSampler( NULL )
	, m_pDX11FontTextureView( NULL )
	, m_pDX11VertexShader( NULL )
	, m_pDX11PixelShader( NULL )
	, m_pDX11InputLayout( NULL )
	, m_pDX11VertexConstantBuffer( NULL )
	, m_pDX11BlendState( NULL )
	, m_pDX11RasterizerState( NULL )
	, m_pDX11VertexBuffer( NULL )
	, m_iVertexBufferSize( 0 )
	, m_pDX11IndexBuffer( NULL )
	, m_iIndexBufferSize( 0 )
{
}

ImwPlatformWindowDX11::~ImwPlatformWindowDX11()
{
	if (m_eType == E_PLATFORM_WINDOW_TYPE_MAIN)
	{
		// Shared
		ImwSafeRelease(m_pDX11FontTexture);
		ImwSafeRelease(m_pDX11FontSampler);
		ImwSafeRelease(m_pDX11FontTextureView);

		ImwSafeRelease(m_pDX11VertexShader);
		ImwSafeRelease(m_pDX11PixelShader);
		ImwSafeRelease(m_pDX11InputLayout);

		ImwSafeRelease(m_pDX11BlendState);
		ImwSafeRelease(m_pDX11RasterizerState);
	}

	ImwSafeRelease(m_pDCompVisual);
	ImwSafeRelease(m_pDCompTarget);
	ImwSafeRelease(m_pDCompDevice);

	ImwSafeRelease(m_pDXGISwapChain);
	ImwSafeRelease(m_pDX11RenderTargetView);

	ImwSafeRelease(m_pDX11VertexBuffer);
	ImwSafeRelease(m_pDX11IndexBuffer);
}

bool ImwPlatformWindowDX11::Init(ImwPlatformWindow* pMain)
{
	if (ImwPlatformWindowEasyWindow::Init(pMain))
	{
		ImwWindowManagerDX11* pWindowManagerDX11 = (ImwWindowManagerDX11*)ImWindow::ImwWindowManager::GetInstance();

		m_pDXGIFactory = pWindowManagerDX11->GetDXGIFactory();
		m_pDX11Device = pWindowManagerDX11->GetDX11Device();
		m_pDX11DeviceContext = pWindowManagerDX11->GetDX11DeviceContext();

		////
		HRESULT iResult;

		if (NULL == pMain)
		{
			// Create the vertex shader
			{
				ID3D10Blob* pVertexShaderBlob = NULL;
				iResult = D3DCompile(c_pVertexShader, strlen(c_pVertexShader), NULL, NULL, NULL, "main", "vs_4_0", 0, 0, &pVertexShaderBlob, NULL);

				if (pVertexShaderBlob == NULL) // NB: Pass ID3D10Blob* pErrorBlob to D3DCompile() to get error showing in (const char*)pErrorBlob->GetBufferPointer(). Make sure to Release() the blob!
				{
					char pErrorMessage[1024];
					FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, NULL, iResult, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pErrorMessage, 1024, NULL);
					MessageBox(NULL, pErrorMessage, TEXT("Error : Can't compile vertex shader"), MB_ICONERROR | MB_OK);
					return false;
				}

				iResult = m_pDX11Device->CreateVertexShader((DWORD*)pVertexShaderBlob->GetBufferPointer(), pVertexShaderBlob->GetBufferSize(), NULL, &m_pDX11VertexShader);
				if (FAILED(iResult))
				{
					char pErrorMessage[1024];
					FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, NULL, iResult, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pErrorMessage, 1024, NULL);
					MessageBox(NULL, pErrorMessage, TEXT("Error : Can't create vertex shader"), MB_ICONERROR | MB_OK);
					return false;
				}

				// Create the input layout
				D3D11_INPUT_ELEMENT_DESC local_layout[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, static_cast<UINT>(offsetof(ImDrawVert, pos)), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,   0, static_cast<UINT>(offsetof(ImDrawVert, uv)),  D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, static_cast<UINT>(offsetof(ImDrawVert, col)), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                };

				iResult = m_pDX11Device->CreateInputLayout(local_layout, 3, pVertexShaderBlob->GetBufferPointer(), pVertexShaderBlob->GetBufferSize(), &m_pDX11InputLayout);
				if (FAILED(iResult))
				{
					char pErrorMessage[1024];
					FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, NULL, iResult, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pErrorMessage, 1024, NULL);
					MessageBox(NULL, pErrorMessage, TEXT("Error : Can't create input layout for vertex shader"), MB_ICONERROR | MB_OK);
					return false;
				}

				// Create the constant buffer
				{
					D3D11_BUFFER_DESC desc;
					desc.ByteWidth = sizeof(VERTEX_CONSTANT_BUFFER);
					desc.Usage = D3D11_USAGE_DYNAMIC;
					desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
					desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
					desc.MiscFlags = 0;
					iResult = m_pDX11Device->CreateBuffer(&desc, NULL, &m_pDX11VertexConstantBuffer);
					if (FAILED(iResult))
					{
						char pErrorMessage[1024];
						FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, NULL, iResult, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pErrorMessage, 1024, NULL);
						MessageBox(NULL, pErrorMessage, TEXT("Error : Can't create constant buffer"), MB_ICONERROR | MB_OK);
						return false;
					}
				}

				ImwSafeRelease(pVertexShaderBlob);
			}

			// Create the pixel shader
			{
				ID3D10Blob* pPixelShaderBlob = NULL;
				iResult = D3DCompile(c_pPixelShader, strlen(c_pPixelShader), NULL, NULL, NULL, "main", "ps_4_0", 0, 0, &pPixelShaderBlob, NULL);
				if (pPixelShaderBlob == NULL)  // NB: Pass ID3D10Blob* pErrorBlob to D3DCompile() to get error showing in (const char*)pErrorBlob->GetBufferPointer(). Make sure to Release() the blob!
				{
					char pErrorMessage[1024];
					FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, NULL, iResult, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pErrorMessage, 1024, NULL);
					MessageBox(NULL, pErrorMessage, TEXT("Error : Can't compile pixel shader"), MB_ICONERROR | MB_OK);
					return false;
				}

				iResult = m_pDX11Device->CreatePixelShader((DWORD*)pPixelShaderBlob->GetBufferPointer(), pPixelShaderBlob->GetBufferSize(), NULL, &m_pDX11PixelShader);
				if (FAILED(iResult))
				{
					char pErrorMessage[1024];
					FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, NULL, iResult, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&pErrorMessage, 1024, NULL);
					MessageBox(NULL, pErrorMessage, TEXT("Error : Can't create pixel shader"), MB_ICONERROR | MB_OK);
					return false;
				}
			}

			// Create the blending setup
			{
				D3D11_BLEND_DESC oBlendDesc;
				ZeroMemory(&oBlendDesc, sizeof(oBlendDesc));
				oBlendDesc.AlphaToCoverageEnable = false;
				oBlendDesc.RenderTarget[0].BlendEnable = true;
				oBlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				oBlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				oBlendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				oBlendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
				oBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
				oBlendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				oBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				m_pDX11Device->CreateBlendState(&oBlendDesc, &m_pDX11BlendState);
			}

			// Create the rasterizer state
			{
				D3D11_RASTERIZER_DESC oRasterizerDesc;
				ZeroMemory(&oRasterizerDesc, sizeof(oRasterizerDesc));
				oRasterizerDesc.FillMode = D3D11_FILL_SOLID;
				oRasterizerDesc.CullMode = D3D11_CULL_NONE;
				oRasterizerDesc.ScissorEnable = true;
				oRasterizerDesc.DepthClipEnable = true;
				m_pDX11Device->CreateRasterizerState(&oRasterizerDesc, &m_pDX11RasterizerState);
			}
		}
		else
		{
			ImwPlatformWindowDX11* pMainWindowDX11 = (ImwPlatformWindowDX11*)pMain;
			m_pDXGIFactory = pMainWindowDX11->m_pDXGIFactory;
			m_pDX11Device = pMainWindowDX11->m_pDX11Device;
			m_pDX11DeviceContext = pMainWindowDX11->m_pDX11DeviceContext;
			m_pDX11FontTexture = pMainWindowDX11->m_pDX11FontTexture;
			m_pDX11FontSampler = pMainWindowDX11->m_pDX11FontSampler;

			m_pDX11VertexShader = pMainWindowDX11->m_pDX11VertexShader;
			m_pDX11PixelShader = pMainWindowDX11->m_pDX11PixelShader;
			m_pDX11InputLayout = pMainWindowDX11->m_pDX11InputLayout;
			m_pDX11VertexConstantBuffer = pMainWindowDX11->m_pDX11VertexConstantBuffer;

			m_pDX11BlendState = pMainWindowDX11->m_pDX11BlendState;
			m_pDX11RasterizerState = pMainWindowDX11->m_pDX11RasterizerState;
		}

		if (!CreateSwapChain())
		{
			MessageBox(NULL, "Error: Can't create swap chain", TEXT("Error : Can't create swap chain"), MB_ICONERROR | MB_OK);
			return false;
		}

		if (!CreateRenderTargetView())
		{
			MessageBox(NULL, "Error : Can't get Buffer of swapchain / Create RenderTargetView", TEXT("Error : Can't get Buffer of swapchain"), MB_ICONERROR | MB_OK);
			return false;
		}

		//Set our Render Target
		m_pDX11DeviceContext->OMSetRenderTargets(1, &m_pDX11RenderTargetView, NULL);

		RegenFontTexture(pMain);

		return true;
	}

	return false;
}

// Composition swap chain requires IDXGIFactory2 / DirectComposition (Windows 8.1+). On older
// systems the window must keep its normal redirection surface for the legacy BitBlt swap chain.
bool ImwPlatformWindowDX11::UseCompositionSwapChain() const
{
	if (m_eType == E_PLATFORM_WINDOW_TYPE_DRAG_PREVIEW)
		return false;
	static const bool bSupported = []() -> bool {
		// Do not use GetVersionExW: unmanifested binaries report 6.2 on Windows 10/11, which
		// would wrongly disable the composition path. Probe the required exports instead.
		HMODULE hDcomp = LoadLibraryW(L"dcomp.dll");
		if (hDcomp == NULL)
			return false;
		const bool bHasCreate = GetProcAddress(hDcomp, "DCompositionCreateDevice") != NULL;
		FreeLibrary(hDcomp);
		HMODULE hDxgi = LoadLibraryW(L"dxgi.dll");
		if (hDxgi == NULL)
			return false;
		const bool bHasFactory1 = GetProcAddress(hDxgi, "CreateDXGIFactory1") != NULL;
		FreeLibrary(hDxgi);
		return bHasCreate && bHasFactory1;
	}();
	return bSupported;
}

bool ImwPlatformWindowDX11::CreateSwapChain()
{
	HWND hWnd = (HWND)m_pWindow->GetHandle();
	int iWidth = 1;
	int iHeight = 1;
	m_pWindow->GetClientSize(&iWidth, &iHeight);
	if (iWidth < 1)
		iWidth = 1;
	if (iHeight < 1)
		iHeight = 1;

	// No-flicker path: composition swap chain hosted by DirectComposition (no redirection
	// surface); resized and presented from WM_NCCALCSIZE before the window adopts the new size.
	if (m_eType != E_PLATFORM_WINDOW_TYPE_DRAG_PREVIEW)
	{
		IDXGIFactory2* pFactory2 = NULL;
		if (SUCCEEDED(m_pDXGIFactory->QueryInterface(__uuidof(IDXGIFactory2), (void**)&pFactory2)) && pFactory2 != NULL)
		{
			DXGI_SWAP_CHAIN_DESC1 oDesc;
			ZeroMemory(&oDesc, sizeof(oDesc));
			oDesc.Width = (UINT)iWidth;
			oDesc.Height = (UINT)iHeight;
			oDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			oDesc.Stereo = FALSE;
			oDesc.SampleDesc.Count = 1;
			oDesc.SampleDesc.Quality = 0;
			oDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			oDesc.BufferCount = 2;
			oDesc.Scaling = DXGI_SCALING_STRETCH; // CreateSwapChainForComposition requires STRETCH
			oDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
			oDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
			oDesc.Flags = 0;

			IDXGISwapChain1* pSwapChain1 = NULL;
			HRESULT hr = pFactory2->CreateSwapChainForComposition(m_pDX11Device, &oDesc, NULL, &pSwapChain1);
			pFactory2->Release();

			if (SUCCEEDED(hr) && pSwapChain1 != NULL)
			{
				IDCompositionDevice* pDevice = NULL;
				IDCompositionTarget* pTarget = NULL;
				IDCompositionVisual* pVisual = NULL;
				typedef HRESULT (WINAPI *DCompositionCreateDeviceFn)(IUnknown*, REFIID, void**);
				static HMODULE hDcomp = LoadLibraryW(L"dcomp.dll");
				DCompositionCreateDeviceFn pCreateDComp = hDcomp ? (DCompositionCreateDeviceFn)GetProcAddress(hDcomp, "DCompositionCreateDevice") : NULL;
				hr = pCreateDComp ? pCreateDComp(NULL, __uuidof(IDCompositionDevice), (void**)&pDevice) : E_FAIL;
				if (SUCCEEDED(hr) && pDevice != NULL)
					hr = pDevice->CreateTargetForHwnd(hWnd, FALSE, &pTarget);
				if (SUCCEEDED(hr) && pTarget != NULL)
					hr = pDevice->CreateVisual(&pVisual);
				if (SUCCEEDED(hr) && pVisual != NULL)
				{
					hr = pTarget->SetRoot(pVisual);
					if (SUCCEEDED(hr))
						hr = pVisual->SetContent(pSwapChain1);
					if (SUCCEEDED(hr))
					{
						D2D_RECT_F oClip = { 0.f, 0.f, (float)iWidth, (float)iHeight };
						hr = pVisual->SetClip(oClip);
					}
					if (SUCCEEDED(hr))
						hr = pDevice->Commit();
				}
				if (SUCCEEDED(hr))
				{
					m_pDCompDevice = pDevice;
					m_pDCompTarget = pTarget;
					m_pDCompVisual = pVisual;
					m_pDXGISwapChain = pSwapChain1;
					m_bCompositionSwapChain = true;
					m_iSwapChainWidth = iWidth;
					m_iSwapChainHeight = iHeight;
					m_iClientWidth = iWidth;
					m_iClientHeight = iHeight;
					m_iClipWidth = iWidth;
					m_iClipHeight = iHeight;
					return true;
				}
				if (pVisual != NULL)
					pVisual->Release();
				if (pTarget != NULL)
					pTarget->Release();
				if (pDevice != NULL)
					pDevice->Release();
				pSwapChain1->Release();
			}
		}
	}

	// Legacy BitBlt swap chain fallback (also used for the layered drag-preview window).
	DXGI_SWAP_CHAIN_DESC oSwapChainDesc;
	ZeroMemory(&oSwapChainDesc, sizeof(DXGI_SWAP_CHAIN_DESC));
	oSwapChainDesc.BufferCount = 1;
	oSwapChainDesc.BufferDesc.Width = (UINT)iWidth;
	oSwapChainDesc.BufferDesc.Height = (UINT)iHeight;
	oSwapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	oSwapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	oSwapChainDesc.OutputWindow = hWnd;
	oSwapChainDesc.SampleDesc.Count = 1;
	oSwapChainDesc.Windowed = true;

	// A window created without a redirection surface can only be shown through composition.
	// Try to turn the legacy redirection surface back on for this fallback path.
	LONG_PTR iExStyle = GetWindowLongPtr(hWnd, GWL_EXSTYLE);
	if ((iExStyle & WS_EX_NOREDIRECTIONBITMAP) != 0)
	{
		SetWindowLongPtr(hWnd, GWL_EXSTYLE, iExStyle & ~((LONG_PTR)WS_EX_NOREDIRECTIONBITMAP));
		SetWindowPos(hWnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		if ((GetWindowLongPtr(hWnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0)
		{
			// The style is creation-only; without DirectComposition the legacy path cannot work.
			return false;
		}
	}

	HRESULT iResult = m_pDXGIFactory->CreateSwapChain(m_pDX11Device, &oSwapChainDesc, &m_pDXGISwapChain);
	if (FAILED(iResult))
		return false;

	iResult = m_pDXGIFactory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
	// Non-fatal, keep going without the association.
	(void)iResult;
	// Non-fatal, keep going without the association.

	m_iSwapChainWidth = iWidth;
	m_iSwapChainHeight = iHeight;
	m_iClientWidth = iWidth;
	m_iClientHeight = iHeight;
	m_iClipWidth = iWidth;
	m_iClipHeight = iHeight;
	m_bClipDirty = false;
	return true;
}

bool ImwPlatformWindowDX11::CreateRenderTargetView()
{
	if (NULL == m_pDXGISwapChain || NULL == m_pDX11Device)
		return false;

	ImwSafeRelease(m_pDX11RenderTargetView);

	ID3D11Texture2D* pBackBuffer = NULL;
	HRESULT iResult = m_pDXGISwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&pBackBuffer);
	if (FAILED(iResult) || NULL == pBackBuffer)
		return false;

	iResult = m_pDX11Device->CreateRenderTargetView(pBackBuffer, NULL, &m_pDX11RenderTargetView);
	pBackBuffer->Release();
	return SUCCEEDED(iResult) && NULL != m_pDX11RenderTargetView;
}

void ImwPlatformWindowDX11::ResizeSwapChain(int iWidth, int iHeight)
{
	if (NULL == m_pDXGISwapChain || iWidth <= 0 || iHeight <= 0)
		return;

	// Composition path: grow-only buffer. Shrinking the swap chain before the window shrinks
	// leaves an uncovered (transparent/black) strip because Present/Commit is not atomic with
	// the window rect change; keeping the buffer at least as large as the old window avoids
	// any gap. The visual clip is set to the logical client size each frame.
	int iBufferWidth = iWidth;
	int iBufferHeight = iHeight;
	if (m_bCompositionSwapChain)
	{
		if (iWidth < m_iSwapChainWidth) iBufferWidth = m_iSwapChainWidth;
		if (iHeight < m_iSwapChainHeight) iBufferHeight = m_iSwapChainHeight;
	}
	if (iBufferWidth == m_iSwapChainWidth && iBufferHeight == m_iSwapChainHeight)
		return;

	m_pDX11DeviceContext->OMSetRenderTargets(0, NULL, NULL);
	ImwSafeRelease(m_pDX11RenderTargetView);

	HRESULT iResult = m_pDXGISwapChain->ResizeBuffers(0, (UINT)iBufferWidth, (UINT)iBufferHeight, DXGI_FORMAT_UNKNOWN, 0);
	if (FAILED(iResult))
	{
		// Restore a usable render target for the old buffers and retry on a later size event.
		CreateRenderTargetView();
		if (NULL != m_pDX11RenderTargetView)
			m_pDX11DeviceContext->OMSetRenderTargets(1, &m_pDX11RenderTargetView, NULL);
		return;
	}

	if (!m_bCompositionSwapChain)
	{
		// Legacy path kept MakeWindowAssociation across resizes.
		m_pDXGIFactory->MakeWindowAssociation((HWND)m_pWindow->GetHandle(), DXGI_MWA_NO_ALT_ENTER);
	}

	m_iSwapChainWidth = iBufferWidth;
	m_iSwapChainHeight = iBufferHeight;
	m_bClipDirty = true;
	CreateRenderTargetView();
	m_pDX11DeviceContext->OMSetRenderTargets(1, &m_pDX11RenderTargetView, NULL);
}

void ImwPlatformWindowDX11::WaitForCompositorClock()
{
	typedef HRESULT (WINAPI *PFN_DCompositionWaitForCompositorClock)(UINT, const HANDLE*, DWORD);
	static PFN_DCompositionWaitForCompositorClock s_pWaitForCompositorClock = NULL;
	static bool s_bResolved = false;
	if (!s_bResolved)
	{
		s_bResolved = true;
		HMODULE hDcomp = GetModuleHandleW(L"dcomp.dll");
		if (hDcomp == NULL)
			hDcomp = LoadLibraryW(L"dcomp.dll");
		if (hDcomp != NULL)
			s_pWaitForCompositorClock = (PFN_DCompositionWaitForCompositorClock)GetProcAddress(hDcomp, "DCompositionWaitForCompositorClock");
	}
	if (s_pWaitForCompositorClock != NULL)
	{
		s_pWaitForCompositorClock(0, NULL, 17);
	}
	else
	{
		// Pre-Windows 11 21H2 fallback: DwmFlush from dwmapi.dll (loaded dynamically so the
		// binary has no import-table dependency on dwmapi.dll).
		typedef HRESULT (WINAPI *PFN_DwmFlush)(void);
		static PFN_DwmFlush s_pDwmFlush = NULL;
		static bool s_bDwmResolved = false;
		if (!s_bDwmResolved)
		{
			s_bDwmResolved = true;
			HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
			if (hDwm != NULL)
				s_pDwmFlush = (PFN_DwmFlush)GetProcAddress(hDwm, "DwmFlush");
		}
		if (s_pDwmFlush != NULL)
			s_pDwmFlush();
	}
}

void ImwPlatformWindowDX11::UpdateCompositionClip(int iWidth, int iHeight, bool bWaitForCompositor)
{
	if (!m_bCompositionSwapChain || NULL == m_pDCompVisual || NULL == m_pDCompDevice)
		return;
	if (iWidth <= 0 || iHeight <= 0)
		return;
	D2D_RECT_F oClip = { 0.f, 0.f, (float)iWidth, (float)iHeight };
	m_pDCompVisual->SetClip(oClip);
	m_pDCompDevice->Commit();
	m_iClipWidth = iWidth;
	m_iClipHeight = iHeight;
	m_bClipDirty = false;
	if (bWaitForCompositor)
	{
		// Make the new-size frame visible before WM_NCCALCSIZE returns and Windows publishes
		// the new window rect (compose-rust #164 / DCompositionWaitForCompositorClock design).
		m_pDCompDevice->WaitForCommitCompletion();
		WaitForCompositorClock();
	}
}

void ImwPlatformWindowDX11::RegenFontTexture(ImwPlatformWindow* pMain)
{
	ImGuiIO& io = ImGui::GetIO();
	if (pMain != NULL)
	{
		//Copy texture reference
		m_pDX11FontTextureView = ((ImwPlatformWindowDX11*)pMain)->m_pDX11FontTextureView;
	}
	else
	{
		ImwSafeRelease(m_pDX11FontTextureView);
		unsigned char* pPixels = NULL;
		int iWidth = 0;
		int iHeight = 0;
		io.Fonts->GetTexDataAsRGBA32(&pPixels, &iWidth, &iHeight);

		D3D11_TEXTURE2D_DESC oTextureDesc;
		ZeroMemory(&oTextureDesc, sizeof(oTextureDesc));
		oTextureDesc.Width = iWidth;
		oTextureDesc.Height = iHeight;
		oTextureDesc.MipLevels = 1;
		oTextureDesc.ArraySize = 1;
		oTextureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		oTextureDesc.SampleDesc.Count = 1;
		oTextureDesc.Usage = D3D11_USAGE_DEFAULT;
		oTextureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		oTextureDesc.CPUAccessFlags = 0;

		D3D11_SUBRESOURCE_DATA oSubResource;
		oSubResource.pSysMem = pPixels;
		oSubResource.SysMemPitch = oTextureDesc.Width * 4;
		oSubResource.SysMemSlicePitch = 0;
		m_pDX11Device->CreateTexture2D(&oTextureDesc, &oSubResource, &m_pDX11FontTexture);

		// Create texture view
		D3D11_SHADER_RESOURCE_VIEW_DESC oShaderResViewDesc;
		ZeroMemory(&oShaderResViewDesc, sizeof(oShaderResViewDesc));
		oShaderResViewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		oShaderResViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		oShaderResViewDesc.Texture2D.MipLevels = oTextureDesc.MipLevels;
		oShaderResViewDesc.Texture2D.MostDetailedMip = 0;
		m_pDX11Device->CreateShaderResourceView(m_pDX11FontTexture, &oShaderResViewDesc, &m_pDX11FontTextureView);


		// Create texture sampler
		D3D11_SAMPLER_DESC oSamplerDesc;
		ZeroMemory(&oSamplerDesc, sizeof(oSamplerDesc));
		oSamplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		oSamplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
		oSamplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
		oSamplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		oSamplerDesc.MipLODBias = 0.f;
		oSamplerDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
		oSamplerDesc.MinLOD = 0.f;
		oSamplerDesc.MaxLOD = 0.f;
		m_pDX11Device->CreateSamplerState(&oSamplerDesc, &m_pDX11FontSampler);
	}
	// Store our identifier
	io.Fonts->TexID = (ImTextureID)m_pDX11FontTextureView;
}

void ImwPlatformWindowDX11::OnClientSize(int iClientWidth, int iClientHeight)
{
	if (NULL != m_pDXGISwapChain && iClientWidth > 0 && iClientHeight > 0)
	{
		const bool bDeferredShrink = m_bPendingDeferredResize &&
			iClientWidth == m_iPendingWidth && iClientHeight == m_iPendingHeight;
		m_bPendingDeferredResize = false;

		ResizeSwapChain(iClientWidth, iClientHeight);
		m_iClientWidth = iClientWidth;
		m_iClientHeight = iClientHeight;
		m_bClipDirty = true;

		// Set up the viewport.
		D3D11_VIEWPORT oViewport;
		oViewport.Width = (float)iClientWidth;
		oViewport.Height = (float)iClientHeight;
		oViewport.MinDepth = 0.0f;
		oViewport.MaxDepth = 1.0f;
		oViewport.TopLeftX = 0;
		oViewport.TopLeftY = 0;
		m_pDX11DeviceContext->RSSetViewports(1, &oViewport);

		// A shrink/mixed resize was deferred from WM_NCCALCSIZE until the window rect actually
		// shrank (the old, larger visual would otherwise expose a transparent strip). Present
		// the new-size frame synchronously now, inside WM_SIZE.
		if (bDeferredShrink && m_bCompositionSwapChain && m_bHasRenderedOnce &&
			NULL != m_pDX11RenderTargetView && !m_bInBeforeResize)
		{
			m_bSynchronousResizePresent = true;
			RepaintNowAtSize(iClientWidth, iClientHeight);
			m_bSynchronousResizePresent = false;
		}
	}
}

void ImwPlatformWindowDX11::OnBeforeClientSize(int iClientWidth, int iClientHeight)
{
	if (!m_bCompositionSwapChain || !m_bHasRenderedOnce || NULL == m_pDXGISwapChain || NULL == m_pContext)
		return;
	if (m_bInBeforeResize || iClientWidth <= 0 || iClientHeight <= 0)
		return;
	if (iClientWidth == m_iClientWidth && iClientHeight == m_iClientHeight)
		return;

	// Only safe between frames; if the resize was triggered from inside OnGui (e.g. the
	// maximize button), let WM_SIZE + the normal frame path handle it.
	ImGuiContext* pCurrentContext = ImGui::GetCurrentContext();
	if ((pCurrentContext != NULL && pCurrentContext->WithinFrameScope) ||
		(m_pContext != NULL && m_pContext->WithinFrameScope) ||
		ImwPlatformWindow::IsContextSet())
		return;

	const bool bGrow = (iClientWidth >= m_iClientWidth && iClientHeight >= m_iClientHeight);
	if (!bGrow)
	{
		// Defer shrink/mixed resizes to WM_SIZE: presenting a smaller visual while the old
		// larger window rect is still live would expose an uncovered transparent strip.
		// The grow-only swap chain buffer keeps the old frame covering the window in between.
		m_bPendingDeferredResize = true;
		m_iPendingWidth = iClientWidth;
		m_iPendingHeight = iClientHeight;
		return;
	}

	m_bInBeforeResize = true;
	ResizeSwapChain(iClientWidth, iClientHeight);
	if (NULL != m_pDX11RenderTargetView && m_iSwapChainWidth >= iClientWidth && m_iSwapChainHeight >= iClientHeight)
	{
		// Grow: resize, paint and present the new-size frame before the window actually grows.
		// The old smaller window clips the larger visual, so no gap is exposed.
		m_bSynchronousResizePresent = true;
		if (RepaintNowAtSize(iClientWidth, iClientHeight))
		{
			m_iClientWidth = iClientWidth;
			m_iClientHeight = iClientHeight;
		}
		m_bSynchronousResizePresent = false;
	}
	m_bInBeforeResize = false;
}

void ImwPlatformWindowDX11::RenderDrawLists(ImDrawData* pDrawData)
{
	if (NULL != m_pDXGISwapChain && NULL != m_pDX11RenderTargetView)
	{
		float fBgColor[4] = { 0.4f, 0.4f, 0.4f, 1.0f };

		m_pDX11DeviceContext->OMSetRenderTargets(1, &m_pDX11RenderTargetView, NULL);

		ImwIsSafe(m_pDX11DeviceContext)->ClearRenderTargetView(m_pDX11RenderTargetView, fBgColor);

		if (m_pDX11VertexBuffer == NULL || m_iVertexBufferSize < pDrawData->TotalVtxCount)
		{
			ImwSafeRelease(m_pDX11VertexBuffer);
			m_iVertexBufferSize = pDrawData->TotalVtxCount + 5000;
			D3D11_BUFFER_DESC oBufferDesc;
			memset(&oBufferDesc, 0, sizeof(D3D11_BUFFER_DESC));
			oBufferDesc.Usage = D3D11_USAGE_DYNAMIC;
			oBufferDesc.ByteWidth = m_iVertexBufferSize * sizeof(ImDrawVert);
			oBufferDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			oBufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			oBufferDesc.MiscFlags = 0;
			if (m_pDX11Device->CreateBuffer(&oBufferDesc, NULL, &m_pDX11VertexBuffer) < 0)
				return;
		}

		if (m_pDX11IndexBuffer == NULL || m_iIndexBufferSize < pDrawData->TotalIdxCount)
		{
			ImwSafeRelease(m_pDX11IndexBuffer);
			D3D11_BUFFER_DESC oBufferDesc;
			m_iIndexBufferSize = pDrawData->TotalIdxCount + 10000;
			memset(&oBufferDesc, 0, sizeof(D3D11_BUFFER_DESC));
			oBufferDesc.Usage = D3D11_USAGE_DYNAMIC;
			oBufferDesc.ByteWidth = m_iIndexBufferSize * sizeof(ImDrawIdx);
			oBufferDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
			oBufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if (m_pDX11Device->CreateBuffer(&oBufferDesc, NULL, &m_pDX11IndexBuffer) < 0)
				return;
		}

		// Copy and convert all vertices into a single contiguous buffer
		D3D11_MAPPED_SUBRESOURCE oMappedVertexBuffer, oMappedIndexBuffer;
		if (m_pDX11DeviceContext->Map(m_pDX11VertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &oMappedVertexBuffer) != S_OK)
			return;
		if (m_pDX11DeviceContext->Map(m_pDX11IndexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &oMappedIndexBuffer) != S_OK)
			return;
		ImDrawVert* pVertexBufferData = (ImDrawVert*)oMappedVertexBuffer.pData;
		ImDrawIdx* pIndexBufferData = (ImDrawIdx*)oMappedIndexBuffer.pData;
		for (int n = 0; n < pDrawData->CmdListsCount; n++)
		{
			const ImDrawList* pCmdList = pDrawData->CmdLists[n];
			memcpy(pVertexBufferData, &pCmdList->VtxBuffer[0], pCmdList->VtxBuffer.size() * sizeof(ImDrawVert));
			memcpy(pIndexBufferData, &pCmdList->IdxBuffer[0], pCmdList->IdxBuffer.size() * sizeof(ImDrawIdx));
			pVertexBufferData += pCmdList->VtxBuffer.size();
			pIndexBufferData += pCmdList->IdxBuffer.size();
		}
		m_pDX11DeviceContext->Unmap(m_pDX11VertexBuffer, 0);
		m_pDX11DeviceContext->Unmap(m_pDX11IndexBuffer, 0);

		// Setup orthographic projection matrix into our constant buffer
		{
			D3D11_MAPPED_SUBRESOURCE oMappedConstantBuffer;
			if (m_pDX11DeviceContext->Map(m_pDX11VertexConstantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &oMappedConstantBuffer) != S_OK)
				return;
			VERTEX_CONSTANT_BUFFER* pConstantBufferData = (VERTEX_CONSTANT_BUFFER*)oMappedConstantBuffer.pData;
			float fL = 0.0f;
			float fR = ImGui::GetIO().DisplaySize.x;
			float fB = ImGui::GetIO().DisplaySize.y;
			float vT = 0.0f;
			float fMVP[4][4] =
			{
				{ 2.0f / (fR - fL),   0.0f,           0.0f,       0.0f },
				{ 0.0f,         2.0f / (vT - fB),     0.0f,       0.0f },
				{ 0.0f,         0.0f,           0.5f,       0.0f },
				{ (fR + fL) / (fL - fR),  (vT + fB) / (fB - vT),    0.5f,       1.0f },
			};
			memcpy(&pConstantBufferData->mvp, fMVP, sizeof(fMVP));
			m_pDX11DeviceContext->Unmap(m_pDX11VertexConstantBuffer, 0);
		}

		BACKUP_DX11_STATE oDeviceContextBackupState;
		oDeviceContextBackupState.Backup(m_pDX11DeviceContext);

		// Setup viewport
		D3D11_VIEWPORT oViewport;
		memset(&oViewport, 0, sizeof(D3D11_VIEWPORT));
		oViewport.Width = ImGui::GetIO().DisplaySize.x;
		oViewport.Height = ImGui::GetIO().DisplaySize.y;
		oViewport.MinDepth = 0.0f;
		oViewport.MaxDepth = 1.0f;
		oViewport.TopLeftX = oViewport.TopLeftY = 0.0f;
		m_pDX11DeviceContext->RSSetViewports(1, &oViewport);

		// Bind shader and vertex buffers
		unsigned int iStride = sizeof(ImDrawVert);
		unsigned int iOffset = 0;
		m_pDX11DeviceContext->IASetInputLayout(m_pDX11InputLayout);
		m_pDX11DeviceContext->IASetVertexBuffers(0, 1, &m_pDX11VertexBuffer, &iStride, &iOffset);
		m_pDX11DeviceContext->IASetIndexBuffer(m_pDX11IndexBuffer, sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
		m_pDX11DeviceContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_pDX11DeviceContext->VSSetShader(m_pDX11VertexShader, NULL, 0);
		m_pDX11DeviceContext->VSSetConstantBuffers(0, 1, &m_pDX11VertexConstantBuffer);
		m_pDX11DeviceContext->PSSetShader(m_pDX11PixelShader, NULL, 0);
		m_pDX11DeviceContext->PSSetSamplers(0, 1, &m_pDX11FontSampler);

		// Setup render state
		const float fBlendFactor[4] = { 0.f, 0.f, 0.f, 0.f };
		m_pDX11DeviceContext->OMSetBlendState(m_pDX11BlendState, fBlendFactor, 0xffffffff);
		m_pDX11DeviceContext->RSSetState(m_pDX11RasterizerState);

		// Render command lists
		int iVertexOffset = 0;
		int iIndexOffset = 0;
		for (int iCommandListIndex = 0; iCommandListIndex < pDrawData->CmdListsCount; iCommandListIndex++)
		{
			const ImDrawList* pCmdList = pDrawData->CmdLists[iCommandListIndex];
			for (int iCommandIndex = 0; iCommandIndex < pCmdList->CmdBuffer.size(); iCommandIndex++)
			{
				const ImDrawCmd* pCommand = &pCmdList->CmdBuffer[iCommandIndex];
				if (pCommand->UserCallback)
				{
					pCommand->UserCallback(pCmdList, pCommand);
				}
				else
				{
					const D3D11_RECT oRect = { (LONG)pCommand->ClipRect.x, (LONG)pCommand->ClipRect.y, (LONG)pCommand->ClipRect.z, (LONG)pCommand->ClipRect.w };
					m_pDX11DeviceContext->PSSetShaderResources(0, 1, (ID3D11ShaderResourceView**)&pCommand->TextureId);
					m_pDX11DeviceContext->RSSetScissorRects(1, &oRect);
					m_pDX11DeviceContext->DrawIndexed(pCommand->ElemCount, pCommand->IdxOffset + iIndexOffset, pCommand->VtxOffset + iVertexOffset);
				}
			}
			iVertexOffset += pCmdList->VtxBuffer.size();
			iIndexOffset += pCmdList->IdxBuffer.size();
		}

		oDeviceContextBackupState.Restore(m_pDX11DeviceContext);

		// Present once (no vblank wait here; a resize frame synchronizes through DirectComposition
		// commit completion + compositor clock in the block below).
		if (m_bCompositionSwapChain && m_bSynchronousResizePresent)
		{
			ImwWindowManagerDX11* pWindowManagerDX11 = (ImwWindowManagerDX11*)ImwWindowManager::GetInstance();
			if (pWindowManagerDX11 != NULL)
				pWindowManagerDX11->SyncIntelOutput();
		}
		m_pDXGISwapChain->Present(0, 0);
		if (m_bCompositionSwapChain)
		{
			const int iFrameWidth = (int)(ImGui::GetIO().DisplaySize.x + 0.5f);
			const int iFrameHeight = (int)(ImGui::GetIO().DisplaySize.y + 0.5f);
			if (m_bSynchronousResizePresent)
				UpdateCompositionClip(iFrameWidth, iFrameHeight, true);
			else if (m_bClipDirty || iFrameWidth != m_iClipWidth || iFrameHeight != m_iClipHeight)
				UpdateCompositionClip(iFrameWidth, iFrameHeight, false);
		}
		m_bHasRenderedOnce = true;
	}
}
