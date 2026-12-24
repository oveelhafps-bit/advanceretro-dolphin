// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later
// TV: linhas de uma tela de tubo, uma por linha da imagem do console

void main()
{
	float4 color = Sample();
	float lines = 480.0;
	// numa janela pequena não cabem 480 linhas: some com o efeito aos poucos em vez de virar um borrão listrado
	float strength = 0.38 * clamp((GetWindowResolution().y / lines - 1.0) * 1.2, 0.0, 1.0);
	float wave = 0.5 + 0.5 * cos(6.2831853 * GetCoordinates().y * lines);
	float3 lit = color.rgb * (1.0 - strength * (1.0 - wave)) * (1.0 + strength * 0.45);
	SetOutput(float4(lit, color.a));
}
