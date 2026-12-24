// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-2.0-or-later
// TV antiga: vidro curvo, linhas, pontos coloridos e cantos mais escuros

void main()
{
	float2 uv = GetCoordinates() * 2.0 - 1.0;
	uv *= 1.0 + 0.045 * float2(uv.y * uv.y, uv.x * uv.x);
	float2 pos = uv * 0.5 + 0.5;
	if (pos.x < 0.0 || pos.x > 1.0 || pos.y < 0.0 || pos.y > 1.0)
	{
		SetOutput(float4(0.0, 0.0, 0.0, 1.0));
		return;
	}
	float2 texel = GetInvResolution();
	float3 color = SampleLocation(pos).rgb * 0.7;
	color += SampleLocation(pos + float2(texel.x, 0.0)).rgb * 0.15;
	color += SampleLocation(pos - float2(texel.x, 0.0)).rgb * 0.15;

	float lines = 480.0;
	float strength = 0.45 * clamp((GetWindowResolution().y / lines - 1.0) * 1.2, 0.0, 1.0);
	float wave = 0.5 + 0.5 * cos(6.2831853 * pos.y * lines);
	color *= 1.0 - strength * (1.0 - wave);

	float column = floor(GetCoordinates().x * GetWindowResolution().x);
	float which = column - 3.0 * floor(column / 3.0);
	float3 mask = float3(0.86, 0.86, 0.86);
	if (which < 0.5)
		mask.r = 1.1;
	else if (which < 1.5)
		mask.g = 1.1;
	else
		mask.b = 1.1;
	color *= mask;

	float2 edge = pos * (1.0 - pos);
	color *= clamp(pow(16.0 * edge.x * edge.y, 0.16), 0.0, 1.0) * 1.28;
	SetOutput(float4(color, 1.0));
}
