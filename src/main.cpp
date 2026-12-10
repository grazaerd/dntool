#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <vector>
#include <fstream>
#include <bit>
#include <sstream>
#include <string>
#include <windows.h>
#include <shobjidl.h>

#include "../ImWindow/Externals/imgui/imgui.h"
#include "../ImWindow/ImWindow/ImwWindow.h"
#include "../ImWindow/ImWindow/ImwWindowManager.h"
#include "../ImWindow/ImWindowDX11/ImwWindowManagerDX11.h"
#include "dir.hpp"
#include "pak/pak_struct.hpp"
#include "util/compress.hpp"
#include "util/file_input.hpp" 
#include "libdeflate.h"

using namespace ImWindow;

class reader_pak {
public:
	void open(std::string file) { pak.open(file, pak.binary | pak.in); }

	std::vector<pak::file_index_decomp> copy_data() {

		if (pak.is_open()) {
			// Retrieve total count of files
			std::uint32_t total = 0u;
			pak.seekg(sizeof(header.filesignature) + sizeof(header.filecount));
			pak.read(std::bit_cast<char*>(&total), sizeof(total));

			std::uint32_t address = 0u;
			for (std::uint32_t i = 0; i != total;) {
				// Retrieve address of file index
				pak.seekg(sizeof(header.filesignature) + sizeof(header.filecount) + sizeof(header.fileindex));
				pak.read(std::bit_cast<char*>(&address), sizeof(address));
				if (address) {
					address += i * sizeof(pak::file_index_decomp);

					pak.seekg(address);

					pak.read(holder.filepath, sizeof(holder.filepath));

					pak.seekg(address + sizeof(holder.filepath) + sizeof(holder.rawsz));
					pak.read(std::bit_cast<char*>(&holder.rawsz), sizeof(holder.rawsz));

					pak.seekg(address + sizeof(holder.filepath) + sizeof(holder.rawsz) + sizeof(holder.decompsz));
					pak.read(std::bit_cast<char*>(&holder.decompsz), sizeof(holder.decompsz));

					pak.seekg(address + sizeof(holder.filepath) + sizeof(holder.rawsz) + sizeof(holder.decompsz) + sizeof(holder.compsz));
					pak.read(std::bit_cast<char*>(&holder.compsz), sizeof(holder.compsz));

					pak.seekg(address + sizeof(holder.filepath) + sizeof(holder.rawsz) + sizeof(holder.decompsz) + sizeof(holder.compsz) + sizeof(holder.offset));
					pak.read(std::bit_cast<char*>(&holder.offset), sizeof(holder.offset));

					vecindex.emplace_back(holder);
				}
				i++;
			}

			return vecindex;
		}

		return {};
	}

private:
    // Pak file index start
	pak::file_index_decomp holder;
	std::vector<std::string> vecpath;
	std::vector<pak::file_index_decomp> vecindex;
    pak::header header;
	std::fstream pak {};
};

class MyImwWindow : public ImwWindow, ImwMenu {
public:
	MyImwWindow(const char* pTitle = "MyImwWindow")
		: ImwWindow()
		, ImwMenu(0, false)
	{
		SetTitle(pTitle);
		m_text[0] = 0;

		ofn.lStructSize = sizeof(ofn);
		ofn.lpstrFile = m_file;
		ofn.nMaxFile = sizeof(m_file);
		ofn.lpstrFilter = "Dragon Nest Pak File (.pak)\0*.pak\0";
		ofn.lpstrInitialDir = "C:\\";
		ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_READONLY;
	}
	virtual void OnGui()
	{
		static std::string var;
		static std::size_t var2;
		static std::vector<std::string> var3;
		static std::vector<pak::file_index_decomp> var4;
		static std::ostringstream sstr;
		static compress comp(6);
		static uint64_t filesz = 0ull;
		static unsigned char* fileout = nullptr;
		static std::ofstream outstream("00Resource", std::ios_base::out | std::ios_base::binary);
		static uint64_t filecount = 0ull;
		static std::wstring folder = L""; 
		static char buffer[MAX_PATH];
		static Directory dir;
		if (ImGui::Button("Open file")) {
			// TODO: error handling
			if (GetOpenFileNameA(&ofn)) {
				// pak.open(m_file);
				// file_in in(m_file);
				// var4 = pak.copy_data();
				// if (comp.work(&fileout, &filesz, in)) {
    //                 outstream.write((const char*)fileout, filesz);
    //                 outstream.close();
				// }
				// filecount = in.file_count();
				// sstr << std::ifstream(m_file, std::ios::in | std::ios::binary).rdbuf();
			}
		}
		// todo fix
		if (ImGui::Button("Select a folder")) {
    		std::strncpy(buffer, dir.get_folder().c_str(), sizeof(buffer) - 1);
            buffer[sizeof(buffer) - 1] = '\0';
        }
		// tree nodes selectable nodes
		// ImGuiTreeNodeFlags_Selected
		ImGui::Text("File Path: %s", m_file);
        // wcstombs(buffer, folder.c_str(), MAX_PATH);
        
        ImGui::Text("Folder Path: %s", buffer);
		// ImGui::Text("File Count: %llu", filecount);
		// ImGui::TextUnformatted("List of files: ");
		static file_in in2;

if (buffer[0] != 0) {
    if (ImGui::Button("Compress")) {

        const std::filesystem::path pt = buffer;

        std::ofstream outstream(
            "00Resource.pak",
            std::ios::binary | std::ios::trunc
        );

        if (!outstream)
            return;

        libdeflate_compressor* compressor = libdeflate_alloc_compressor(12);

        if (!compressor) {
            return;
        }

        for (const auto& dir_entry : std::filesystem::recursive_directory_iterator(pt)) {

            if (!dir_entry.is_regular_file()) {
                continue;
            }

            if (!dir_entry.path().has_extension()) {
                continue;
            }

            const auto path = dir_entry.path();

            std::ifstream input(path, std::ios::binary);

            std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());

            if (data.empty()) {
                continue;
            }

            const size_t max_compressed_size = libdeflate_zlib_compress_bound(compressor, data.size());

            std::vector<std::uint8_t> compressed(max_compressed_size);

            const size_t compressed_size = libdeflate_zlib_compress(compressor,data.data(), data.size(), compressed.data(), compressed.size());

            if (compressed_size == 0) {
                continue;
            }

            // std::uint64_t original_size = data.size();
            // std::uint64_t final_size = compressed_size;

            // outstream.write(reinterpret_cast<const char*>(&original_size), sizeof(original_size));

            // outstream.write(reinterpret_cast<const char*>(&final_size), sizeof(final_size));

            outstream.write(reinterpret_cast<const char*>(compressed.data()), compressed_size);
        }

        libdeflate_free_compressor(compressor);
    }
}

		// for(int i = 0; i != sstr.str().size(); i++) {
		//     ImGui::SameLine();
		//     ImGui::Text("%02X", sstr.str().c_str()[i]);
		// }
		// pak::file_index_decomp temp = {};
		// for (pak::file_index_decomp& s : var4) {
		// 	ImGui::TextUnformatted(s.filepath);
		// 	// ImGui::Text("%08x", s.rawsz);
		// 	// ImGui::Text("%08x", s.decompsz);
		// 	// ImGui::Text("%08x", s.compsz);
		// 	// ImGui::Text("%08x", s.offset);
		// }
		
   //          const int ITEMS_COUNT = var4.size();
   //          static ImGuiSelectionBasicStorage selection;
   //          // ImGui::Text("Selection: %d/%d", selection.Size, ITEMS_COUNT);
			// const ImVec2 avail = ImGui::GetContentRegionAvail();
   //          if (ImGui::BeginChild("##Files", ImVec2(avail.x, ImGui::GetFontSize() * 20), 0, ImGuiWindowFlags_HorizontalScrollbar))
   //          {
   //              ImGuiMultiSelectFlags flags = ImGuiMultiSelectFlags_ClearOnEscape | ImGuiMultiSelectFlags_BoxSelect1d;
   //              ImGuiMultiSelectIO* ms_io = ImGui::BeginMultiSelect(flags, selection.Size, ITEMS_COUNT);
   //              selection.ApplyRequests(ms_io);

   //              for (int n = 0; n < ITEMS_COUNT; n++)
   //              {
   //                  char label[4096];
   //                  snprintf(label, sizeof(label), "%s", var4[n].filepath);
   //                  bool item_is_selected = selection.Contains((ImGuiID)n);
   //                  ImGui::SetNextItemSelectionUserData(n);
   //                  ImGui::Selectable(label, item_is_selected);
   //              }

   //              ms_io = ImGui::EndMultiSelect();
   //              selection.ApplyRequests(ms_io);
   //          }
   //          ImGui::EndChild();

		// ImGui::ShowMetricsWindow();
	}

	virtual void OnMenu()
	{

	}
	
	reader_pak pak;
	OPENFILENAMEA ofn {};
	char m_file[260] {};
	char m_text[512] {};
};
class MyImwWindow2 : public ImwWindow, ImwMenu {
public:
	MyImwWindow2(const char* pTitle = "MyImwWindow")
		: ImwWindow(ImWindow::E_WINDOW_MODE_ALONE)
		, ImwMenu(0, false)
	{
		SetTitle(pTitle);
		m_pText[0] = 0;

		ofn.lStructSize = sizeof(ofn);
		ofn.lpstrFile = mfile;
		ofn.nMaxFile = sizeof(mfile);
		ofn.lpstrFilter = "Dragon Nest Pak File (.pak)\0*.pak\0";
		ofn.lpstrInitialDir = "C:\\";
		ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_READONLY;
	}
	virtual void OnGui()
	{
		static std::string var;
		static std::size_t var2;
		static std::vector<std::string> var3;
		static std::vector<pak::file_index_decomp> var4;
		if (ImGui::Button("Open file")) {
			// TODO: error handling
			if (GetOpenFileNameA(&ofn)) {
				pak.open(mfile);
				var4 = pak.copy_data();
			}
		}
		// tree nodes selectable nodes
		// ImGuiTreeNodeFlags_Selected
		ImGui::Text("File Path: %s", mfile);
		ImGui::TextUnformatted("List of files: ");
		for (pak::file_index_decomp& s : var4) {
			ImGui::TextUnformatted(s.filepath);
			// ImGui::Text("%08x", s.rawsz);
			// ImGui::Text("%08x", s.decompsz);
			// ImGui::Text("%08x", s.compsz);
			// ImGui::Text("%08x", s.offset);
		}
		ImGuiTreeNodeFlags node_flags = ImGuiTreeNodeFlags_Leaf;
		ImGui::TreeNodeEx("Resource", node_flags);
		ImGui::TreePop();
		// if (GetAsyncKeyState(0x0)) {
		// 	// add clicked leaf + 1 +1 etc
		// }
		// ImGui::Text("%zu",var2);
		// ImGui::InputText("Input", m_pText, 512);
		static const char* ExampleNames[] =
		{
			"Artichoke", "Arugula", "Asparagus", "Avocado", "Bamboo Shoots", "Bean Sprouts", "Beans", "Beet", "Belgian Endive", "Bell Pepper",
			"Bitter Gourd", "Bok Choy", "Broccoli", "Brussels Sprouts", "Burdock Root", "Cabbage", "Calabash", "Capers", "Carrot", "Cassava",
			"Cauliflower", "Celery", "Celery Root", "Celcuce", "Chayote", "Chinese Broccoli", "Corn", "Cucumber"
		};

            // Use default selection.Adapter: Pass index to SetNextItemSelectionUserData(), store index in Selection
            const int ITEMS_COUNT = 50;
            static ImGuiSelectionBasicStorage selection;
            ImGui::Text("Selection: %d/%d", selection.Size, ITEMS_COUNT);
			
            // The BeginChild() has no purpose for selection logic, other that offering a scrolling region.
            if (ImGui::BeginChild("##Basket", ImVec2(100, ImGui::GetFontSize() * 20), 0, ImGuiWindowFlags_HorizontalScrollbar))
            {
                ImGuiMultiSelectFlags flags = ImGuiMultiSelectFlags_ClearOnEscape | ImGuiMultiSelectFlags_BoxSelect1d;
                ImGuiMultiSelectIO* ms_io = ImGui::BeginMultiSelect(flags, selection.Size, ITEMS_COUNT);
                selection.ApplyRequests(ms_io);

                for (int n = 0; n < ITEMS_COUNT; n++)
                {
                    char label[64];
                    sprintf(label, "Object %05d: %s", n, ExampleNames[n % IM_ARRAYSIZE(ExampleNames)]);
                    bool item_is_selected = selection.Contains((ImGuiID)n);
                    ImGui::SetNextItemSelectionUserData(n);
                    ImGui::Selectable(label, item_is_selected);
                }

                ms_io = ImGui::EndMultiSelect();
                selection.ApplyRequests(ms_io);
            }
            ImGui::EndChild();

		// ImGui::ShowMetricsWindow();
	}

	virtual void OnMenu()
	{

	}
	reader_pak pak;
	OPENFILENAMEA ofn {};
	char mfile[260] {};
	char m_pText[512] {};
};
class PlaceholderWindow : public ImWindow::ImwWindow
{
public:
	PlaceholderWindow()
		: ImwWindow(ImWindow::E_WINDOW_MODE_PLACEHOLDER)
	{
	}

	virtual void OnGui()
	{

	}
};
class MyImwWindow3 : public ImwWindow, ImwMenu {
public:
	MyImwWindow3(const char* pTitle = "Output")
		: ImwWindow()
		, ImwMenu(0, false) {
		SetTitle(pTitle);

	}

	virtual void OnGui() {

		ImGui::Text("Todo");

	}

	virtual void OnMenu() {}
};


void InitMain() {
	ImWindow::ImwWindowManager& oMgr = *ImWindow::ImwWindowManager::GetInstance();
	ImGuiStyle& style = ImGui::GetStyle();

	style.Colors[ImGuiCol_WindowBg] = ImVec4(0.095f, 0.095f, 0.095f, 1.f);
	style.Colors[ImGuiCol_ChildBg] = ImVec4(0.204f, 0.204f, 0.204f, 1.f);
	style.Colors[ImGuiCol_MenuBarBg] = style.Colors[ImGuiCol_WindowBg];
	oMgr.SetMainTitle("DnTools WIP");

    ImwWindow* pWindow1 = new MyImwWindow("Files");
    ImwWindow* pWindow2 = new MyImwWindow3();

	oMgr.Dock(pWindow1);
	oMgr.DockWith(pWindow2, pWindow1, ImWindow::E_DOCK_ORIENTATION_RIGHT, 0.7f);
}



int main() {
	ImwWindowManagerDX11 oMgr2(true);
	oMgr2.Init();
	
	InitMain();
	
	while (oMgr2.Run(false) && oMgr2.Run(true)) {
		Sleep(16);
	}

	ImGui::Shutdown();

    return 0;
}
