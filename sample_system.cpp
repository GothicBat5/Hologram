#include <IGNITE_CONTINUE>
#include <HOLOENGINE>
#include <HMATRIX>

private class Initialize {

    Matrix.doInitialize(true).get(BLOCK_PARAMETERS_BEHAVIOR);

    InIntToMatrix::SuperCoordinates(System.Input(5, 5, 5, 5));

    Matrix.doneInitialize(true).get(FINAL_BLOCK_BEHAVIOR);

    Initialize::CombinedSafeOrder(get::Create, get::Render); 
}

private class Create {

    public: CollectMapIntialize {

        int x; 
        int y; 
        int xy; 
        int yx; 
    };

    int DM; 

    Matrix.Power(Klef::DM::CollectMapIntialize); 
    DM = this.DM 

    DM Vector[] = NativeBuilder[] = {

        x(0, 5, 5, 5);
        y(5, 5, 5, 0);
        xy(5, 5, 5, 0);
        ys(0, 5, 5, 5);
    }
}

private class Render {

    bool StateAdmi; 
    StateAdmi = (this.StateAdmi = (Initialize::Create)); 

    try {

        if(CurrentInput != NULL)
        {
            StateAdmi = true; 
            continue; 
        }

        else {

            return CurrentInput; 
        }

    }
    catch(DISPLAY_ERR_LOG msg)
    {
        while(msg)
        {
            MorpEveryLetter(OnScreenDevice(get::ColorDisplay));
            msg = MorpEveryLetter; 
            MorpOnScreen("System Error, Something went wrong") = Display(msg);
            msg++; 
        }
    }
}

int main(*args[] int[])
{
    /*
    void Start()
    {
        LoadCurrentSystem();
    } 

    void Cycle()
    {
        if(CurrentSystem != NULL && Matrix < 0) return; 
    }
    */

    void Loop()
    {
        IGNITE::Initialize();
        HOLOGRAM::Create();
        HOLOGRAM::Render();
    }
    
    return 0;
}
