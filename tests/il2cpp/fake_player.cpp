// A stand-in for UnityPlayer.dll: it looks up every il2cpp function by name and keeps the address,
// the way the real one does. FAKE_PLAYER_RENAMED: the names are scrambled, as a protected game's are.
// FAKE_PLAYER_NO_GETTERS: the small getters are not looked up at all.
#include <windows.h>

#include <cstdio>
#include <cstdlib>

#ifdef FAKE_PLAYER_RENAMED
#define NAME(n) "q7_" #n
constexpr int PREFIX = 3;
#else
#define NAME(n) "il2cpp_" #n
constexpr int PREFIX = 7;
#endif

#define FUNCTIONS(X) \
    X(domain_get) X(thread_attach) X(domain_get_assemblies) X(assembly_get_image) X(image_get_class_count) \
    X(image_get_class) X(class_get_parent) X(class_get_fields) X(class_get_methods) X(field_get_flags) \
    X(type_get_type) X(method_get_name) X(method_get_param_count) X(method_get_flags) X(method_get_return_type) \
    X(runtime_invoke) X(object_get_class) X(object_unbox) X(thread_current) X(thread_detach) \
    X(class_get_properties) X(class_from_name) X(class_get_type) X(class_from_type) X(class_is_enum) \
    X(class_enum_basetype) X(class_is_valuetype) X(class_value_size) X(class_get_flags) X(class_is_interface) \
    X(class_has_attribute) X(class_get_declaring_type) X(class_instance_size) X(class_get_interfaces) \
    X(class_get_events) X(class_get_nested_types) X(class_get_element_class) X(class_array_element_size) \
    X(class_is_assignable_from) X(field_static_get_value) X(field_static_set_value) X(property_get_name) \
    X(property_get_get_method) X(property_get_set_method) X(type_get_name) X(type_get_object) X(type_is_byref) \
    X(method_get_param) X(method_get_param_name) X(method_is_generic) X(string_new) X(array_length) \
    X(gc_wbarrier_set_field) X(format_exception) X(free)
#define GETTERS(X) \
    X(class_get_name) X(class_get_namespace) X(image_get_name) X(field_get_name) X(field_get_offset) \
    X(field_get_type)

// The test hides the fake game's exports by renaming them to jl2cpp_.
static __declspec(noinline) void* look(HMODULE game, const char* name)
{
    char full[128];
    snprintf(full, sizeof full, "il2cpp_%s", name + PREFIX);
    if (auto f = GetProcAddress(game, full)) return (void*)f;
    full[0] = 'j';
    return (void*)GetProcAddress(game, full);
}

#define SLOT(n) void* slot_##n;
FUNCTIONS(SLOT)
GETTERS(SLOT)
int g_missing;

extern "C" __declspec(dllexport) void fake_player_fill(HMODULE game)
{
#define LOOK(n) if (!(slot_##n = look(game, NAME(n)))) g_missing++;
    FUNCTIONS(LOOK)
#ifndef FAKE_PLAYER_NO_GETTERS
    GETTERS(LOOK)
#endif
    if (getenv("FAKE_BAD_SLOT")) slot_domain_get = &g_missing;  // not code
}
