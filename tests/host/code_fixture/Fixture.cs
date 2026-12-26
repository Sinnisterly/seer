// What tests/host/code.cpp asks the C# reader about. The order gives the tokens: type
// 0x02000002, field 0x04000001, method 0x06000001.
namespace Fixture
{
    public class Player
    {
        public int Health = 100;

        public void Damage(int amount)
        {
            Health -= amount;
            if (Health < 0) Health = 0;
        }
    }
}
