Scriptname XDI extends ScriptObject Native Hidden
{XDI framework functions, implemented by DragonGlass.}

Struct SceneLink
    Scene targetScene
    int phase
EndStruct

; The XDI release whose behaviour these functions provide.
int Function GetVersionCode() native global

; Links the INFO to a scene and phase, started when the INFO is spoken. None removes the link.
Function SetSceneLink(TopicInfo akTopicInfo, Scene akScene, int aiPhase) native global

; The INFO's scene link, or None when it has none.
SceneLink Function GetSceneLink(TopicInfo akTopicInfo) native global

; Clears the INFO's said-once state so a Say Once response can be offered and spoken again.
Function ResetSaid(TopicInfo akTopicInfo) native global
