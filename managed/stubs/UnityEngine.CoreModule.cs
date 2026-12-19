// Compile-time stand-in for Unity's UnityEngine.CoreModule. The bridge only
// needs the MonoBehaviour base class name to subclass it. This file is never
// shipped: at runtime Mono binds the reference to the game's real module.
namespace UnityEngine
{
    public class Object { }
    public class Component : Object { }
    public class Behaviour : Component { }
    public class MonoBehaviour : Behaviour { }
}
