
#ifndef __IM_WINDOW_MANAGER_DX11_H__
#define __IM_WINDOW_MANAGER_DX11_H__

#include "../ImwConfig.h"

#include "../ImWindowEasyWindow/ImwWindowManagerEasyWindow.h"

struct IDXGIFactory;
struct IDXGISwapChain;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGIOutput;

namespace ImWindow
{
	class ImwWindowManagerDX11 : public ImwWindowManagerEasyWindow
	{
	public:
		ImwWindowManagerDX11(bool bCustomFrame);
		virtual							~ImwWindowManagerDX11();

		IDXGIFactory*					GetDXGIFactory() const { return m_pDXGIFactory; }
		ID3D11Device*					GetDX11Device() const { return m_pDX11Device; }
		ID3D11DeviceContext*			GetDX11DeviceContext() const { return m_pDX11DeviceContext; }

		// Intel iGPU workaround from the noflicker_directx_window reference: wait for a VBlank
		// on the Intel adapter's output before presenting the resized frame. No-op without Intel.
		void							SyncIntelOutput() const;
	protected:
		virtual bool					InternalInit();
		virtual void					InternalDestroy();
		virtual bool					CanCreateMultipleWindow() { return true; }
		virtual ImwPlatformWindow*		CreatePlatformWindow(EPlatformWindowType eType, ImwPlatformWindow* pParent);

		virtual float					GetTitleBarHeight() const;
		virtual void					PaintTitleBar(ImwPlatformWindow* pPlatformWindow, bool bDrawTitle);
	protected:
		IDXGIFactory*					m_pDXGIFactory;
		ID3D11Device*					m_pDX11Device;
		ID3D11DeviceContext*			m_pDX11DeviceContext;
		IDXGIOutput*					m_pIntelOutput;
	};
}

#endif //__IM_WINDOW_MANAGER_DX11_H__
