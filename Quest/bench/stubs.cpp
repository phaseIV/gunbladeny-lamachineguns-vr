// Never called in the speed test: no drawing, no network, no message boxes
static long Nothing() { return 0; }
extern "C" {
long SDLNet_ResolveHost() { return 0; }
long SDLNet_TCP_Close() { return 0; }
long SDLNet_TCP_GetPeerAddress() { return 0; }
long SDLNet_TCP_Open() { return 0; }
long SDLNet_TCP_Send() { return 0; }
long SDL_ShowSimpleMessageBox() { return 0; }
}
