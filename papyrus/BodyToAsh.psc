Scriptname BodyToAsh Hidden
{Burns a dead body to an ash pile. Same steps as the vanilla magicAttachAshPileOnDeath script. Called by BodyToAsh.dll.}

Function Burn(Actor akBody, Activator akPile, EffectShader akFlames, Float afBurn) Global
	akBody.SetCriticalStage(3) ; CritStage_DisintegrateStart
	akFlames.Play(akBody, -1.0)
	Utility.Wait(afBurn)
	akBody.AttachAshPile(akPile)
	Utility.Wait(1.65)
	akFlames.Stop(akBody)
	akBody.SetAlpha(0.0, True)
	akBody.SetCriticalStage(4) ; CritStage_DisintegrateEnd
EndFunction
