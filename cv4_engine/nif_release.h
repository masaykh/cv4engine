// nif_release.h — lets go of a list of NIF blocks safely.
//
// ~NiSkinInstance writes to its bones through raw pointers, so every skin must go
// while all the nodes are alive. In a plain vector of blocks the bones can be
// freed first, which corrupts the heap. Declare one right after ReadNifList().
#pragma once
#include <niflib.h>
#include <obj/NiAVObject.h>
#include <obj/NiGeometry.h>
#include <vector>

namespace cv4engine {
struct NifRelease {
    std::vector<Niflib::NiObjectRef>& all;
    explicit NifRelease(std::vector<Niflib::NiObjectRef>& blocks) : all(blocks) {}
    NifRelease(const NifRelease&) = delete;
    NifRelease& operator=(const NifRelease&) = delete;
    ~NifRelease()
    {
        for (const Niflib::NiObjectRef& o : all) {
            if (Niflib::NiAVObjectRef a = Niflib::DynamicCast<Niflib::NiAVObject>(o)) a->ClearControllers();
            if (Niflib::NiGeometryRef g = Niflib::DynamicCast<Niflib::NiGeometry>(o)) g->UnbindSkin();
        }
        /* The list holds the skins too: let everything but the nodes go first. */
        for (Niflib::NiObjectRef& o : all)
            if (!Niflib::DynamicCast<Niflib::NiAVObject>(o)) o = nullptr;
    }
};
} // namespace cv4engine
