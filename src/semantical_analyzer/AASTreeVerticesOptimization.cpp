#include "AASTreeVertices.h"


void aast::Entity::optimize() {

}


void aast::Program::optimize() {
	for (int i = 0; i < this->classDeclarations.size(); i++)
		this->classDeclarations.at(i)->optimize();
}


void aast::ClassDeclaration::optimize() {
	this->classBody->optimize();
}


void aast::ClassBody::optimize() {
	for (int i = 0; i < this->classStatements.size(); i++)
		this->classStatements.at(i)->optimize();
}


void aast::MethodDeclaration::optimize() {
	this->body->optimize();
}


void converseExpression(aast::Expression* expression, aast::LocalDeclaration* declaration) {
	aast::IdentifierBeginningExpression* idExpression = dynamic_cast<aast::IdentifierBeginningExpression*>(expression);
	if (!idExpression) return;
	if (idExpression->getIdentifier() != declaration->getName()) return;
	if (!idExpression->getAccessesAndCalls()->size() || dynamic_cast<aast::Access*>(idExpression->getAccessesAndCalls()->at(0)))
		idExpression->setIdentifier("."s + idExpression->getIdentifier());
}
void alphaConverse(aast::LocalDeclaration* declaration, aast::AnyBody* body) {
	for (int i = 0; i < body->getStatements()->size(); i++) {
		aast::LocalDeclaration* localDeclaration = dynamic_cast<aast::LocalDeclaration*>(body->getStatements()->at(i));
		if (localDeclaration && localDeclaration->getName() == declaration->getName() && declaration->getEnclosing() != body) return;
		aast::IdentifierBeginningExpression* idExpression = dynamic_cast<aast::IdentifierBeginningExpression*>(body->getStatements()->at(i));
		converseExpression(idExpression, declaration);
		aast::Assignment* assignment = dynamic_cast<aast::Assignment*>(body->getStatements()->at(i));
		if (assignment) {
			converseExpression(assignment->getExpression1(), declaration);
			converseExpression(assignment->getExpression2(), declaration);
			continue;
		}
		aast::IfStatement* ifStatement = dynamic_cast<aast::IfStatement*>(body->getStatements()->at(i));
		if (ifStatement) {
			converseExpression(ifStatement->getCondition(), declaration);
			alphaConverse(declaration, ifStatement->getTrueBody());
			alphaConverse(declaration, ifStatement->getFalseBody());
			continue;
		}
		aast::WhileStatement* whileStatement = dynamic_cast<aast::WhileStatement*>(body->getStatements()->at(i));
		if (whileStatement) {
			converseExpression(whileStatement->getCondition(), declaration);
			alphaConverse(declaration, whileStatement->getBody());
			continue;
		}
		aast::ReturnStatement* returnStatement = dynamic_cast<aast::ReturnStatement*>(body->getStatements()->at(i));
		if (returnStatement) converseExpression(returnStatement->getExpression(), declaration);
	}
}
void aast::AnyBody::optimize() {
	vector<int> removeThese;
	vector<aast::AnyBody*> bodies;
	for (int i = 0; i < this->statements.size(); i++) {
		aast::IfStatement* ifStatement = dynamic_cast<aast::IfStatement*>(this->statements.at(i));
		if (!ifStatement) continue;
		aast::LiteralBeginningExpression* literalExpression = dynamic_cast<aast::LiteralBeginningExpression*>(ifStatement->getCondition());
		if (!literalExpression) continue;
		if (literalExpression->getAccessesAndCalls()->size()) return;
		if (dynamic_cast<aast::IdentifierBeginningExpression*>(dynamic_cast<aast::Assignment*>(literalExpression->getLiteralCreationStatements()->at(1))->getExpression2())->getIdentifier() == "systemAllocateBoolean_1")
			bodies.push_back(ifStatement->getTrueBody());
		else
			bodies.push_back(ifStatement->getFalseBody());
		removeThese.push_back(i);
	}
	vector<aast::Statement*>* newStatements = new vector<aast::Statement*>();
	for (int i = 0; i < this->statements.size(); i++) {
		int instead = false;
		for (int j = 0; j < removeThese.size(); j++)
			if (removeThese[j] == i) {
				for (int k = 0; k < bodies[j]->getStatements()->size(); k++) {
					aast::LocalDeclaration* mbLocalDeclaration = dynamic_cast<aast::LocalDeclaration*>(bodies[j]->getStatements()->at(k));
					if (mbLocalDeclaration) {
						aast::LocalDeclaration* local = dynamic_cast<aast::LocalDeclaration*>(this->statements.at(i)->getEnclosing()->searchHere(mbLocalDeclaration->getName(), nullptr));
						if (local && local->getName() == mbLocalDeclaration->getName())
							for (int k = 0; k < this->statements.size(); k++)
								if (this->statements.at(k) == local) { 
									alphaConverse(mbLocalDeclaration, bodies[j]);
									mbLocalDeclaration->setName("."s + mbLocalDeclaration->getName());
								}
								else if (k == i) break;
					}
					newStatements->push_back(bodies[j]->getStatements()->at(k));
				}
				instead = true;
			}
		if (instead) continue;
		newStatements->push_back(this->statements.at(i));
	}
	this->statements = *newStatements;
}


void aast::WhileStatement::optimize() {
	this->body->optimize();
}


void aast::ConstructorDeclaration::optimize() {
	this->body->optimize();
}
