#include "plugin.hpp"

Plugin* pluginInstance;

void init(Plugin* p) {
	pluginInstance = p;
	p->addModel(modelFax);
	p->addModel(modelMarble);
	p->addModel(modelGendy);
	p->addModel(modelAlias);
	p->addModel(modelPvSynth);
	p->addModel(modelOddDiode);
	p->addModel(modelPhaser);
	p->addModel(modelAliasFilter);
	p->addModel(modelCoil);
	p->addModel(modelWeirdFuzz);
	p->addModel(modelRaster);
	p->addModel(modelRasterX4);
}
