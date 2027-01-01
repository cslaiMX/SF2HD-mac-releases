// ---- SF2HD: PALANCA Y CRUCETA A LA VEZ. Se incluye una sola vez, desde intf/input/win32/inp_dinput.cpp.
// El juego guarda un solo codigo por direccion: el eje X/Y (0x4000-0x4003) o la cruceta 1 (0x4010-0x4013). De fabrica el J1 usa el eje, y muchos
// arcade stick mandan su palanca como cruceta: los botones iban y la palanca no. Aqui, si las direcciones de un mando estan puestas en uno de los
// dos, vale tambien el otro. Si el jugador usa los dos (la cruceta para otra cosa), cada uno queda como el lo puso.
// La fuente que NO esta asignada solo cuenta despues de haberse visto en reposo: hay mandos que declaran ejes o crucetas que no tienen y los dejan
// clavados en un extremo. Si las dos se mueven, manda la cruceta (nunca izquierda y derecha juntas).
// Solo lectura del mando de este PC: en red viaja lo mismo que si la direccion estuviera asignada.
struct Sf2hdPalanca {
	unsigned char usa;			// 1 = eje X/Y asignado, 2 = cruceta 1 asignada, 3 = los dos (no se mezclan), 0 = ninguno
	unsigned char reposo;		// 1 = los dos ejes vistos en el centro, 2 = la cruceta vista suelta
};
// sub = subcodigo asignado (0x00-0x03 eje, 0x10-0x13 cruceta; en ese orden izquierda, derecha, arriba, abajo). Devuelve -1 si no hay nada que mezclar.
static int Sf2hdPalancaLee(Sf2hdPalanca& p, unsigned sub, bool hayEjes, long x, long y, bool hayCruceta, unsigned long cruceta)
{
	const long ZONA = 0x4000; const bool eje = sub < 4, cruz = sub >= 0x10 && sub < 0x14;
	const bool suelta = !hayCruceta || (cruceta & 0xFFFF) == 0xFFFF;
	if (hayEjes && x >= -ZONA && x <= ZONA && y >= -ZONA && y <= ZONA) p.reposo |= 1;
	if (hayCruceta && suelta) p.reposo |= 2;
	if ((!eje && !cruz) || (p.usa != 1 && p.usa != 2)) return -1;
	const unsigned d = sub & 3; const bool valeCruz = hayCruceta && (p.usa == 2 || (p.reposo & 2)), valeEje = hayEjes && (p.usa == 1 || (p.reposo & 1));
	if (valeCruz && !suelta) switch (d) {
		case 0: return cruceta >= 22500 && cruceta <= 31500;
		case 1: return cruceta >= 4500 && cruceta <= 13500;
		case 2: return cruceta >= 31500 || cruceta <= 4500;
		default: return cruceta >= 13500 && cruceta <= 22500;
	}
	if (!valeEje) return 0;
	return d == 0 ? x < -ZONA : d == 1 ? x > ZONA : d == 2 ? y < -ZONA : y > ZONA;
}
