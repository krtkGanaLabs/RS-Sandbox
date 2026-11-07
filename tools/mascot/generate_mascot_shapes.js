// Turns RedSquirrelMascot.svg into RedSquirrelMascotShapes.h (triangles + outlines).
// Run only when the drawing changes:  node generate_mascot_shapes.js <svg> <header>
// Needs Node and Playwright (Chromium measures the curves).
const fs = require('fs');
const { chromium } = require('playwright');

const svgPath = process.argv[2] || 'RedSquirrelMascot.svg';
const headerPath = process.argv[3] || 'RedSquirrelMascotShapes.h';

// Render order index -> animated part. Everything not listed belongs to the body.
const TAIL = new Set([0, 1, 2, 3]);
const EAR = new Set([13]);
const EYE = new Set([17, 18, 19]);
// Shade bands that must stay inside another shape: band index -> parent index.
const CLIP_TO = { 1: 0, 2: 0, 5: 4 };

async function sampleShapes() {
	const browser = await chromium.launch();
	const page = await browser.newPage();
	await page.setContent(`<html><body>${fs.readFileSync(svgPath, 'utf8')}</body></html>`);
	const shapes = await page.evaluate(() => {
		const svg = document.querySelector('svg');
		const toRoot = svg.getCTM().inverse();
		const result = [];
		svg.querySelectorAll('path,ellipse,circle,use').forEach((element) => {
			if (element.closest('defs')) return;
			const geometry = element.tagName === 'use'
				? document.querySelector(element.getAttribute('href'))
				: element;
			const matrix = toRoot.multiply(element.getCTM());
			const length = geometry.getTotalLength();
			const count = Math.max(24, Math.ceil(length / 2.4));
			const points = [];
			for (let i = 0; i < count; i++) {
				const local = geometry.getPointAtLength((length * i) / count);
				const world = new DOMPoint(local.x, local.y).matrixTransform(matrix);
				points.push([+world.x.toFixed(2), +world.y.toFixed(2)]);
			}
			const style = getComputedStyle(element);
			const d = geometry.getAttribute('d') || '';
			result.push({
				points,
				closed: element.tagName !== 'path' || /z\s*$/i.test(d.trim()),
				fill: style.fill,
				stroke: style.stroke,
				strokeWidth: parseFloat(style.strokeWidth),
				opacity: parseFloat(style.opacity),
			});
		});
		return result;
	});
	await browser.close();
	return shapes;
}

function signedArea(points) {
	let area = 0;
	for (let i = 0; i < points.length; i++) {
		const [x1, y1] = points[i];
		const [x2, y2] = points[(i + 1) % points.length];
		area += x1 * y2 - x2 * y1;
	}
	return area / 2;
}

function inside(polygon, [x, y]) {
	let hit = false;
	for (let i = 0, j = polygon.length - 1; i < polygon.length; j = i++) {
		const [xi, yi] = polygon[i];
		const [xj, yj] = polygon[j];
		if ((yi > y) !== (yj > y) && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) hit = !hit;
	}
	return hit;
}

function nearestOnBoundary(polygon, [x, y]) {
	let best = null;
	let bestDistance = Infinity;
	for (let i = 0; i < polygon.length; i++) {
		const [ax, ay] = polygon[i];
		const [bx, by] = polygon[(i + 1) % polygon.length];
		const dx = bx - ax;
		const dy = by - ay;
		const t = Math.max(0, Math.min(1, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy || 1)));
		const px = ax + t * dx;
		const py = ay + t * dy;
		const distance = (px - x) ** 2 + (py - y) ** 2;
		if (distance < bestDistance) {
			bestDistance = distance;
			best = [+px.toFixed(2), +py.toFixed(2)];
		}
	}
	return best;
}

function clipInto(polygon, parent) {
	return polygon.map((point) => (inside(parent, point) ? point : nearestOnBoundary(parent, point)));
}

function removeDuplicates(points) {
	const kept = [];
	for (const point of points) {
		const last = kept[kept.length - 1];
		if (!last || Math.hypot(point[0] - last[0], point[1] - last[1]) > 0.05) kept.push(point);
	}
	const first = kept[0];
	const last = kept[kept.length - 1];
	if (kept.length > 1 && Math.hypot(first[0] - last[0], first[1] - last[1]) <= 0.05) kept.pop();
	return kept;
}

// Ear clipping; returns indices into `points`.
function triangulate(points) {
	const order = points.map((_, index) => index);
	if (signedArea(points) < 0) order.reverse();
	const triangles = [];
	const cross = (a, b, c) => (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
	const inTriangle = (p, a, b, c) => cross(a, b, p) >= 0 && cross(b, c, p) >= 0 && cross(c, a, p) >= 0;
	let guard = 0;
	while (order.length > 3 && guard++ < 100000) {
		let clipped = false;
		for (let i = 0; i < order.length; i++) {
			const ia = order[(i + order.length - 1) % order.length];
			const ib = order[i];
			const ic = order[(i + 1) % order.length];
			const [a, b, c] = [points[ia], points[ib], points[ic]];
			if (cross(a, b, c) <= 1e-6) continue;
			const blocked = order.some((index) => index !== ia && index !== ib && index !== ic && inTriangle(points[index], a, b, c));
			if (blocked) continue;
			triangles.push(ia, ib, ic);
			order.splice(i, 1);
			clipped = true;
			break;
		}
		if (!clipped) order.splice(0, 1);   // degenerate leftover; drop a point and continue
	}
	if (order.length === 3) triangles.push(...order);
	return triangles;
}

function parseColor(css, opacity) {
	const match = css.match(/rgba?\(([^)]+)\)/);
	if (!match) return null;
	const [r, g, b, a = 1] = match[1].split(',').map(Number);
	const alpha = Math.round(255 * a * opacity);
	return `IM_COL32(${r}, ${g}, ${b}, ${alpha})`;
}

const literal = (value) => (Number.isInteger(value) ? `${value}.0f` : `${value}f`);

function partOf(index) {
	if (TAIL.has(index)) return 'MascotPart::Tail';
	if (EAR.has(index)) return 'MascotPart::Ear';
	if (EYE.has(index)) return 'MascotPart::Eye';
	return 'MascotPart::Body';
}

async function main() {
	const shapes = await sampleShapes();
	const polygons = shapes.map((shape) => removeDuplicates(shape.points));
	for (const [band, parent] of Object.entries(CLIP_TO)) {
		polygons[band] = removeDuplicates(clipInto(polygons[band], polygons[parent]));
	}

	const allPoints = [];
	const allIndices = [];
	const entries = [];
	shapes.forEach((shape, index) => {
		const points = polygons[index];
		const firstPoint = allPoints.length;
		points.forEach((point) => allPoints.push(point));
		const part = partOf(index);
		const fill = shape.fill.startsWith('url(')
			? { kind: 'MascotPaint::Glow', color: 'IM_COL32(245, 154, 44, 255)', colorTop: 'IM_COL32(255, 210, 94, 255)' }
			: { kind: 'MascotPaint::Fill', color: parseColor(shape.fill, shape.opacity) };
		if (shape.fill !== 'none') {   // SVG fills open paths as if closed
			const indices = triangulate(points);
			const firstIndex = allIndices.length;
			indices.forEach((i) => allIndices.push(i));
			const bounds = points.reduce((b, [, y]) => [Math.min(b[0], y), Math.max(b[1], y)], [Infinity, -Infinity]);
			entries.push({ part, paint: fill.kind, color: fill.color, colorTop: fill.colorTop || fill.color,
				top: bounds[0], bottom: bounds[1], width: 0, firstPoint, pointCount: points.length,
				firstIndex, indexCount: indices.length, closed: true });
		}
		if (shape.stroke !== 'none') {
			const outline = shape.strokeWidth >= 2.9;   // the theme outline; thinner strokes are face lines
			entries.push({ part, paint: outline ? 'MascotPaint::Outline' : 'MascotPaint::Line',
				color: parseColor(shape.stroke, 1), colorTop: parseColor(shape.stroke, 1), top: 0, bottom: 0,
				width: shape.strokeWidth, firstPoint, pointCount: points.length, firstIndex: 0, indexCount: 0,
				closed: shape.closed });
		}
	});

	const lines = [];
	lines.push('#pragma once');
	lines.push('// Generated by tools/mascot/generate_mascot_shapes.js from RedSquirrelMascot.svg. Do not edit.');
	lines.push('');
	lines.push('#include <cstdint>');
	lines.push('');
	lines.push('#include "imgui.h"');
	lines.push('');
	lines.push('namespace redsquirrel');
	lines.push('{');
	lines.push('\tenum class MascotPart : uint8_t { Body, Tail, Ear, Eye };');
	lines.push('\tenum class MascotPaint : uint8_t { Fill, Glow, Outline, Line };');
	lines.push('');
	lines.push('\tstruct MascotShape');
	lines.push('\t{');
	lines.push('\t\tMascotPart part;');
	lines.push('\t\tMascotPaint paint;');
	lines.push('\t\tImU32 color;         // Glow: bottom colour');
	lines.push('\t\tImU32 colorTop;      // Glow: top colour');
	lines.push('\t\tfloat top, bottom;   // Glow: vertical extent in drawing units');
	lines.push('\t\tfloat width;         // Outline and Line');
	lines.push('\t\tuint16_t firstPoint, pointCount;');
	lines.push('\t\tuint32_t firstIndex, indexCount;');
	lines.push('\t\tbool closed;');
	lines.push('\t};');
	lines.push('');
	lines.push('');
	lines.push(`\tinline constexpr float kMascotPoints[] = {`);
	for (let i = 0; i < allPoints.length; i += 6) {
		lines.push('\t\t' + allPoints.slice(i, i + 6).map(([x, y]) => `${literal(x)}, ${literal(y)}`).join(', ') + ',');
	}
	lines.push('\t};');
	lines.push('');
	lines.push(`\tinline constexpr uint16_t kMascotIndices[] = {`);
	for (let i = 0; i < allIndices.length; i += 24) lines.push('\t\t' + allIndices.slice(i, i + 24).join(', ') + ',');
	lines.push('\t};');
	lines.push('');
	lines.push('\tinline const MascotShape kMascotShapes[] = {');
	for (const e of entries) {
		lines.push(`\t\t{ ${e.part}, ${e.paint}, ${e.color}, ${e.colorTop}, ${e.top.toFixed(1)}f, ${e.bottom.toFixed(1)}f, ${literal(e.width)}, ${e.firstPoint}, ${e.pointCount}, ${e.firstIndex}, ${e.indexCount}, ${e.closed} },`);
	}
	lines.push('\t};');
	lines.push('}');
	fs.writeFileSync(headerPath, lines.join('\n') + '\n');
	console.log(`${shapes.length} shapes, ${entries.length} draw entries, ${allPoints.length} points, ${allIndices.length / 3} triangles`);
}

main();
