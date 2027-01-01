// SF2HD v24 LUZ: datos por cuadro que el adaptador FBNeo entrega al blitter D3D9 (vid_directx9.cpp) para el sombreador
// de luz (sf2hd/<paquete de luz>/luz.hlsl). Solo presentacion; se rellena con el cuadro que se dibuja, sin estado.
#pragma once

struct Sf2hdGpuLight {
	int valid;                     // 1 = este cuadro se presenta con el escenario por capas iluminado
	const unsigned* aux;           // 1536x896: A = material, R,G = normal XY, B = profundidad
	float c[10][4];                // constantes c0..c9 del sombreador (ver luz.hlsl)
	float lights[16][4];           // c10..c25: X, Y (px de salida 1920x1080), intensidad, emision relativa
	int nlights;
	float rows[256][4];            // textura de filas: x = desplazamiento del Scroll2 (px nativos), y = velocidad de la fila
	int diag_frame;                // numero de cuadro emulado (solo para volcados de diagnostico)
	int pack;                      // v24f: paquete de luz de este cuadro (texturas y sombreador)
	float extra[16][4];            // v24f: constantes c30.. (Bison: faroles c30..c37; v24i generico: color de cada luz c30..c45)
	float top[3][4];               // v24g: constantes c26..c28: luz superior de los luchadores (ver luz.json "luz_superior")
	float zone[8][4];              // v24n: c46..c52 zona de sombra del piso (ver luz.hlsl del paquete de Chun-Li)
	// v24q: reflejo planar del piso (pipeline "fighters"): c56..c63 (c54/c55 los pone el blitter en las pasadas de desenfoque);
	// rows = textura de la region del piso por fila nativa (x, fila, dentro); behind = escenario debajo de luchadores/efectos/sombras.
	int refl_on; const unsigned* behind; float refl[8][4];
	// v24s: sol del Buda (Sagat): c64..c66 (ver luz.hlsl: cS0 activo, X, Y, radio; cS1 desplazamiento del mapa de S1; cS2 centros)
	int sun_on; float sun[3][4];
	// v24t: color de cada poder en los pipelines de Guile y Bison: c70..c85 (rgb; w = 1 si el color es propio, 0 = azul del Hadouken)
	float lcol[16][4];
	// v24v: particulas de impacto del cuadro (sf2hd/core/sf2hd_fx.h, sin estado). fx_quads: fx_n primitivas de 13 float (cabeza x y,
	// cola x y, radio, intensidad, color rgb lineal, linea del suelo, arco, centro blanco, halo), en px HD del lienzo 1536x896.
	// fx_dips: bajadas locales (x, y, fuerza, radio). fx_par: ganancia, fuerza del reflejo, bajada (factor), modo del reflejo
	// (0 = sin piso mojado, 1 = mascara del pipeline "fighters", 2 = Bison). fx_s2y: Scroll2 vertical (px nativos, Bison).
	int fx_n; const float* fx_quads; int fx_ndips; float fx_dips[4][4]; float fx_par[4]; float fx_s2y;
	// v24y: rayos de luz horneados de Blanka (rayos-blanka-v2): c86..c90 (ver luz_generico_v24y.hlsl: cY0 activo, s3x, s3y, fila del piso;
	// cY1 contador F de la ROM, sol x, sol y, v de la copa; cY2 u0, escala, tamano del mapa; cY3 referencias; cY4 luz L (xyz), nivel).
	int rays_on; float rays[5][4];
};

// NULL si este cuadro no lleva luz. El puntero vale hasta el siguiente cuadro dibujado.
const Sf2hdGpuLight* Sf2hdGetLight();
// Carpeta del paquete de luz (con '/' final) o NULL si no hay paquete de luz.
const char* Sf2hdLightPackDir();
int Sf2hdLightPackCount();
const char* Sf2hdLightPackDirAt(int i);
const char* Sf2hdLightPackKind(int i);
// v24q: mascara del reflejo planar de la configuracion i (R reflectividad, G charcos, B canto) o NULL.
const char* Sf2hdLightReflMap(int i);
// v24y: mapa de los rayos (R haz, G entorno, con raiz cuadrada) de la configuracion i, o NULL.
const char* Sf2hdLightRaysMap(int i);
// v24s: mapa del cielo de S1 (R cielo, G ruido) y patrones angulares de los rayos del sol de la configuracion i, o NULL.
const char* Sf2hdLightSunMap(int i);
const char* Sf2hdLightSunLut(int i);
// v24v: sombreador de las particulas de impacto (ruta) o NULL si la tabla de emisivos no trae particulas.
const char* Sf2hdLightFxShader();
